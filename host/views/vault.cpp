#include "vault.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSet>
#include <QThread>
#include <QUrl>
#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "app.h"
#include "monocypher.h"

#if defined(Q_OS_WIN)
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif
#if defined(Q_OS_LINUX)
#include <sys/syscall.h>
#endif

namespace {

constexpr int kVersion = 1;
constexpr uint32_t kMemoryKib = 256 * 1024;
constexpr uint32_t kPasses = 3;
constexpr int kSaltSize = 16;
constexpr int kNonceSize = 24;
constexpr int kMacSize = 16;
constexpr int kMinLength = 10;
constexpr qint64 kVerifiedFor = 2 * 60 * 1000;

QString VaultPath() { return ProfileDir() + "/thuthi-vault.json"; }
qint64 Now() { return QDateTime::currentMSecsSinceEpoch(); }

const uint8_t* U8(const QByteArray& bytes) {
  return reinterpret_cast<const uint8_t*>(bytes.constData());
}
uint8_t* U8(QByteArray& bytes) {
  return reinterpret_cast<uint8_t*>(bytes.data());
}

QByteArray RandomBytes(int size) {
  QByteArray bytes(size, Qt::Uninitialized);
  // The generator of the operating system, made for keys.
  QRandomGenerator::system()->generate(bytes.begin(), bytes.end());
  return bytes;
}

// Bytes that are overwritten when they go out of use.
class Wiped {
 public:
  explicit Wiped(QByteArray bytes) : bytes_(std::move(bytes)) {}
  ~Wiped() { crypto_wipe(bytes_.data(), static_cast<size_t>(bytes_.size())); }
  Wiped(const Wiped&) = delete;
  Wiped& operator=(const Wiped&) = delete;
  QByteArray& bytes() { return bytes_; }

 private:
  QByteArray bytes_;
};

// nonce + mac + ciphertext. |about| is not secret but has to be the same when
// opening it, so that nothing can be put in the place of something else.
QByteArray Seal(const uint8_t* key, const QByteArray& plain,
                const QByteArray& about) {
  QByteArray sealed = RandomBytes(kNonceSize);
  sealed.resize(kNonceSize + kMacSize + plain.size());
  uint8_t* out = U8(sealed);
  crypto_aead_lock(out + kNonceSize + kMacSize, out + kNonceSize, key, out,
                   U8(about), static_cast<size_t>(about.size()), U8(plain),
                   static_cast<size_t>(plain.size()));
  return sealed;
}

bool Open(const uint8_t* key, const QByteArray& sealed,
          const QByteArray& about, QByteArray& plain) {
  const qsizetype size = sealed.size() - kNonceSize - kMacSize;
  if (size < 0) return false;
  plain.resize(size);
  const uint8_t* in = U8(sealed);
  return crypto_aead_unlock(U8(plain), in + kNonceSize, key, in, U8(about),
                            static_cast<size_t>(about.size()),
                            in + kNonceSize + kMacSize,
                            static_cast<size_t>(size)) == 0;
}

// Keys for different uses, made from the one of the vault.
void SubKey(const SecretKey& key, const char* use, SecretKey& into) {
  crypto_blake2b_keyed(into.data(), SecretKey::kSize, key.data(),
                       SecretKey::kSize, reinterpret_cast<const uint8_t*>(use),
                       std::strlen(use));
}

QByteArray AboutLogin(const QString& origin, const QString& user) {
  return "thuthi-browser login\n" + origin.toUtf8() + '\n' + user.toUtf8();
}
// The way the key is made is covered too: it cannot be weakened in the file.
QByteArray AboutKey(const QJsonObject& kdf) {
  return "thuthi-browser vault key\n" +
         QJsonDocument(kdf).toJson(QJsonDocument::Compact);
}
const QByteArray kAboutData = "thuthi-browser vault data";

QByteArray FromBase64(const QJsonValue& value) {
  return QByteArray::fromBase64(value.toString().toLatin1());
}
QString ToBase64(const QByteArray& bytes) {
  return QString::fromLatin1(bytes.toBase64());
}

QJsonObject NewKdf() {
  QJsonObject kdf;
  kdf["name"] = "argon2id";
  kdf["memory"] = static_cast<int>(kMemoryKib);
  kdf["passes"] = static_cast<int>(kPasses);
  kdf["salt"] = ToBase64(RandomBytes(kSaltSize));
  return kdf;
}

std::unique_ptr<SecretKey> NewKey() {
  auto key = std::make_unique<SecretKey>();
  Wiped random(RandomBytes(SecretKey::kSize));
  std::memcpy(key->data(), random.bytes().constData(), SecretKey::kSize);
  return key;
}

}  // namespace

SecretKey::SecretKey() {
#if defined(Q_OS_WIN)
  mapped_ = 4096;
  data_ = static_cast<uint8_t*>(VirtualAlloc(
      nullptr, mapped_, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!data_) std::abort();
  VirtualLock(data_, mapped_);
#else
  mapped_ = static_cast<size_t>(sysconf(_SC_PAGESIZE));
  void* memory = MAP_FAILED;
#if defined(Q_OS_LINUX) && defined(SYS_memfd_secret)
  // Not even the kernel can read it afterwards, let alone a debugger.
  const int fd = static_cast<int>(syscall(SYS_memfd_secret, 0));
  if (fd >= 0) {
    if (ftruncate(fd, static_cast<off_t>(mapped_)) == 0) {
      memory = mmap(nullptr, mapped_, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    }
    close(fd);
  }
#endif
  if (memory == MAP_FAILED) {
    memory = mmap(nullptr, mapped_, PROT_READ | PROT_WRITE,
                  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) std::abort();
    mlock(memory, mapped_);
#if defined(MADV_DONTDUMP)
    madvise(memory, mapped_, MADV_DONTDUMP);
#endif
  }
  data_ = static_cast<uint8_t*>(memory);
#endif
}

SecretKey::~SecretKey() {
  crypto_wipe(data_, kSize);
#if defined(Q_OS_WIN)
  VirtualFree(data_, 0, MEM_RELEASE);
#else
  munmap(data_, mapped_);
#endif
}

Vault* Vault::instance() {
  static Vault* instance = new Vault();
  // The timer may be late, after sleep for one. Nobody gets in before it.
  instance->lockIfUnused();
  return instance;
}

Vault::Vault() {
  QFile file(VaultPath());
  if (file.open(QIODevice::ReadOnly)) {
    file_ = QJsonDocument::fromJson(file.readAll()).object();
  }
  if (file.exists() &&
      (file_["version"].toInt() != kVersion || !file_["kdf"].isObject() ||
       !file_["key"].isString() || !file_["data"].isString())) {
    damaged_ = true;
    file_ = QJsonObject();
  }
  // By the clock, not by a timer for the whole time: a computer that sleeps
  // stops timers.
  lock_timer_.setInterval(20 * 1000);
  connect(&lock_timer_, &QTimer::timeout, this, &Vault::lockIfUnused);
}

void Vault::lockIfUnused() {
  if (!key_ || lock_after_ <= 0) return;
  const qint64 unused = Now() - last_use_;
  // Less than nothing: somebody set the clock back.
  if (unused < 0 || unused > lock_after_ * 60000LL) lock();
}

Vault::State Vault::state() const {
  return key_ ? State::kOpen : file_.isEmpty() ? State::kNone : State::kLocked;
}

bool Vault::justVerified() const {
  const qint64 since = Now() - verified_;
  return key_ && since >= 0 && since < kVerifiedFor;
}

QString Vault::weakness(const QString& password) {
  if (password.size() < kMinLength) {
    return QStringLiteral("%1자 이상이어야 합니다").arg(kMinLength);
  }
  QSet<QChar> different;
  int steps = 0;  // "abcdef", "987654"
  for (int i = 0; i < password.size(); ++i) {
    different.insert(password.at(i));
    if (i > 0 &&
        std::abs(password.at(i).unicode() - password.at(i - 1).unicode()) <= 1) {
      ++steps;
    }
  }
  if (different.size() < 5 || steps > password.size() / 2) {
    return QStringLiteral("같은 글자나 이어지는 글자가 너무 많습니다");
  }
  return QString();
}

bool Vault::accepts(const QString& origin) {
  const QUrl url(origin);
  if (url.host().isEmpty()) return false;
  if (url.scheme() == "https") return true;
  if (url.scheme() != "http") return false;
  const QString host = url.host();
  return host == "localhost" || host.endsWith(".localhost") ||
         QHostAddress(host).isLoopback();
}

// ------------------------------------------------------- opening and closing

void Vault::deriveKey(const QJsonObject& kdf, const QString& password,
                      std::function<void(std::shared_ptr<SecretKey>)> then) {
  const auto memory = static_cast<uint32_t>(kdf["memory"].toInt());
  const auto passes = static_cast<uint32_t>(kdf["passes"].toInt());
  const QByteArray salt = FromBase64(kdf["salt"]);
  busy_ = true;
  emit changed();
  auto secret = std::make_shared<Wiped>(
      password.normalized(QString::NormalizationForm_C).toUtf8());
  auto key = std::make_shared<SecretKey>();
  auto ok = std::make_shared<bool>(false);
  worker_ = QThread::create([secret, key, ok, salt, memory, passes]() {
    if (memory < 8 || memory > 4 * 1024 * 1024 || passes < 1 || passes > 64 ||
        salt.size() != kSaltSize) {
      return;
    }
    const size_t size = static_cast<size_t>(memory) * 1024;
    void* work = std::malloc(size);
    if (!work) return;
    const crypto_argon2_config config = {CRYPTO_ARGON2_ID, memory, passes, 1};
    const crypto_argon2_inputs inputs = {
        U8(secret->bytes()), U8(salt),
        static_cast<uint32_t>(secret->bytes().size()),
        static_cast<uint32_t>(salt.size())};
    crypto_argon2(key->data(), SecretKey::kSize, work, config, inputs,
                  crypto_argon2_no_extras);
    std::free(work);  // Monocypher has wiped it
    *ok = true;
  });
  connect(worker_, &QThread::finished, this, [this, key, ok, then]() {
    worker_->deleteLater();
    worker_ = nullptr;
    busy_ = false;
    then(*ok ? key : nullptr);
    emit changed();
  });
  worker_->start();
}

void Vault::shutdown() {
  if (worker_) worker_->wait(5000);
  lock();
}

bool Vault::openKey(const SecretKey& password_key) {
  Wiped plain{QByteArray()};
  if (!Open(password_key.data(), FromBase64(file_["key"]),
            AboutKey(file_["kdf"].toObject()), plain.bytes()) ||
      plain.bytes().size() != static_cast<qsizetype>(SecretKey::kSize)) {
    return false;
  }
  if (!key_) key_ = std::make_unique<SecretKey>();
  std::memcpy(key_->data(), plain.bytes().constData(), SecretKey::kSize);
  return true;
}

// The two only change together: a file with one from before and one from after
// could never be opened again.
void Vault::sealKey(const SecretKey& password_key, const QJsonObject& kdf) {
  const Wiped plain(QByteArray(reinterpret_cast<const char*>(key_->data()),
                               SecretKey::kSize));
  file_["key"] = ToBase64(Seal(password_key.data(),
                               const_cast<Wiped&>(plain).bytes(),
                               AboutKey(kdf)));
  file_["kdf"] = kdf;
}

void Vault::create(const QString& password, Done done) {
  if (busy_ || state() != State::kNone || !weakness(password).isEmpty()) {
    done(false);
    return;
  }
  const QJsonObject kdf = NewKdf();
  deriveKey(kdf, password, [this, kdf, done](
                               std::shared_ptr<SecretKey> password_key) {
    // Whatever is there may still be saved by someone, so it is not replaced.
    bool ok = password_key &&
              (!QFile::exists(VaultPath()) ||
               QFile::rename(VaultPath(),
                             VaultPath() + ".old-" +
                                 QDateTime::currentDateTime().toString(
                                     "yyyyMMdd-hhmmss")));
    if (ok) {
      key_ = NewKey();
      file_["version"] = kVersion;
      sealKey(*password_key, kdf);
      ok = write();
    }
    if (ok) {
      damaged_ = false;
      verified_ = Now();
      touch();
    } else {
      key_.reset();
      file_ = QJsonObject();
    }
    done(ok);
  });
}

void Vault::unlock(const QString& password, Done done) {
  if (busy_ || state() == State::kNone) {
    done(false);
    return;
  }
  deriveKey(file_["kdf"].toObject(), password, [this, done](
                               std::shared_ptr<SecretKey> password_key) {
    const bool was_open = key_ != nullptr;
    const bool ok = password_key && openKey(*password_key) &&
                    (was_open || readContent());
    if (ok) {
      verified_ = Now();
      touch();
    } else if (!was_open) {
      lock();
    }
    done(ok);
  });
}

void Vault::changePassword(const QString& old_password,
                           const QString& new_password, Done done) {
  if (!weakness(new_password).isEmpty()) {
    done(false);
    return;
  }
  unlock(old_password, [this, new_password, done](bool ok) {
    if (!ok) {
      done(false);
      return;
    }
    const QJsonObject kdf = NewKdf();
    deriveKey(kdf, new_password,
              [this, kdf, done](std::shared_ptr<SecretKey> password_key) {
                done(password_key && key_ && changeKeys(*password_key, kdf));
              });
  });
}

// The key of the vault changes as well. With the old one, an old copy of the
// file and the old password would open everything saved from now on.
bool Vault::changeKeys(const SecretKey& password_key, const QJsonObject& kdf) {
  std::unique_ptr<SecretKey> key = NewKey();
  SecretKey old_logins_key;
  SecretKey new_logins_key;
  SubKey(*key_, "login passwords", old_logins_key);
  SubKey(*key, "login passwords", new_logins_key);
  QList<Login> logins = logins_;
  for (Login& login : logins) {
    const QByteArray about = AboutLogin(login.origin, login.user);
    Wiped plain{QByteArray()};
    if (!Open(old_logins_key.data(), login.sealed, about, plain.bytes())) {
      return false;
    }
    login.sealed = Seal(new_logins_key.data(), plain.bytes(), about);
  }
  const QJsonObject before = file_;
  key_.swap(key);
  logins_.swap(logins);
  sealKey(password_key, kdf);
  if (write()) return true;
  key_.swap(key);
  logins_.swap(logins);
  file_ = before;
  return false;
}

void Vault::lock() {
  const bool was_open = key_ != nullptr;
  key_.reset();
  logins_.clear();
  never_.clear();
  verified_ = 0;
  lock_timer_.stop();
  if (was_open) emit changed();
}

void Vault::destroy() {
  if (busy_) return;
  lock();
  file_ = QJsonObject();
  damaged_ = false;
  QFile::remove(VaultPath());
  emit changed();
}

void Vault::touch() {
  last_use_ = Now();
  if (!lock_timer_.isActive()) lock_timer_.start();
}

// ------------------------------------------------------------------ content

bool Vault::readContent() {
  Wiped plain{QByteArray()};
  SecretKey data_key;
  SubKey(*key_, "vault data", data_key);
  if (!Open(data_key.data(), FromBase64(file_["data"]), kAboutData,
            plain.bytes())) {
    return false;
  }
  const QJsonObject content = QJsonDocument::fromJson(plain.bytes()).object();
  logins_.clear();
  never_.clear();
  for (const QJsonValue& value : content["logins"].toArray()) {
    logins_.append({value["origin"].toString(), value["user"].toString(),
                    static_cast<qint64>(value["used"].toDouble()),
                    FromBase64(value["password"])});
  }
  for (const QJsonValue& value : content["never"].toArray()) {
    never_.append(value.toString());
  }
  return true;
}

bool Vault::write() {
  if (!key_) return false;
  QJsonArray logins;
  for (const Login& login : std::as_const(logins_)) {
    QJsonObject o;
    o["origin"] = login.origin;
    o["user"] = login.user;
    o["used"] = static_cast<double>(login.used);
    o["password"] = ToBase64(login.sealed);
    logins.append(o);
  }
  QJsonObject content;
  content["logins"] = logins;
  content["never"] = QJsonArray::fromStringList(never_);
  Wiped plain(QJsonDocument(content).toJson(QJsonDocument::Compact));
  SecretKey data_key;
  SubKey(*key_, "vault data", data_key);
  file_["data"] = ToBase64(Seal(data_key.data(), plain.bytes(), kAboutData));

  QDir().mkpath(ProfileDir());
  QSaveFile file(VaultPath());
  if (!file.open(QIODevice::WriteOnly)) return false;
  file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
  file.write(QJsonDocument(file_).toJson(QJsonDocument::Compact));
  return file.commit();
}

Login* Vault::find(const QString& origin, const QString& user) {
  for (Login& login : logins_) {
    if (login.origin == origin && login.user == user) return &login;
  }
  return nullptr;
}

QList<Login> Vault::loginsFor(const QString& origin) const {
  QList<Login> found;
  for (const Login& login : logins_) {
    if (login.origin == origin) found.append(login);
  }
  std::stable_sort(
      found.begin(), found.end(),
      [](const Login& a, const Login& b) { return a.used > b.used; });
  return found;
}

std::optional<QString> Vault::password(const QString& origin,
                                       const QString& user) const {
  const Login* login = const_cast<Vault*>(this)->find(origin, user);
  if (!key_ || !login) return std::nullopt;
  SecretKey login_key;
  SubKey(*key_, "login passwords", login_key);
  Wiped plain{QByteArray()};
  if (!Open(login_key.data(), login->sealed, AboutLogin(origin, user),
            plain.bytes())) {
    return std::nullopt;
  }
  return QString::fromUtf8(plain.bytes());
}

bool Vault::save(const QString& origin, const QString& user,
                 const QString& password) {
  if (!key_ || !accepts(origin) || password.isEmpty()) return false;
  SecretKey login_key;
  SubKey(*key_, "login passwords", login_key);
  Wiped plain(password.toUtf8());
  const QList<Login> before = logins_;
  Login* login = find(origin, user);
  if (!login) {
    logins_.append({origin, user, 0, QByteArray()});
    login = &logins_.last();
  }
  login->used = Now();
  login->sealed =
      Seal(login_key.data(), plain.bytes(), AboutLogin(origin, user));
  touch();
  const bool ok = write();
  if (!ok) logins_ = before;
  emit changed();
  return ok;
}

std::optional<int> Vault::saveAll(const QList<NewLogin>& logins) {
  if (!key_) return std::nullopt;
  SecretKey login_key;
  SubKey(*key_, "login passwords", login_key);
  const QList<Login> before = logins_;
  int count = 0;
  for (const NewLogin& from : logins) {
    if (!accepts(from.origin) || from.password.isEmpty()) continue;
    Login* login = find(from.origin, from.user);
    if (login && login->used >= from.changed) continue;
    if (login && password(from.origin, from.user) == from.password) continue;
    if (!login) {
      logins_.append({from.origin, from.user, 0, QByteArray()});
      login = &logins_.last();
    }
    Wiped plain(from.password.toUtf8());
    login->used = from.changed;
    login->sealed = Seal(login_key.data(), plain.bytes(),
                         AboutLogin(from.origin, from.user));
    ++count;
  }
  touch();
  if (count == 0) return 0;
  const bool ok = write();
  if (!ok) logins_ = before;
  emit changed();
  return ok ? std::optional<int>(count) : std::nullopt;
}

bool Vault::remove(const QString& origin, const QString& user) {
  if (!key_) return false;
  const QList<Login> before = logins_;
  logins_.removeIf([&](const Login& login) {
    return login.origin == origin && login.user == user;
  });
  touch();
  const bool ok = write();
  if (!ok) logins_ = before;
  emit changed();
  return ok;
}

void Vault::noteUse(const QString& origin, const QString& user) {
  Login* login = find(origin, user);
  if (!key_ || !login) return;
  login->used = Now();
  touch();
  write();
}

void Vault::setNever(const QString& origin, bool never) {
  if (!key_) return;
  never_.removeAll(origin);
  if (never) never_.append(origin);
  touch();
  write();
  emit changed();
}
