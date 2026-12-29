#include "updater.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QSaveFile>
#include <QStorageInfo>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <functional>
#include <utility>

#include "monocypher-ed25519.h"
#include "version.h"

#if defined(Q_OS_LINUX)
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif
#if defined(Q_OS_MACOS)
#include <libproc.h>
#include <sys/stdio.h>
#include <unistd.h>
#include <vector>
#include "mac/cookie_key.h"
#endif
#if defined(Q_OS_WIN)
#include <windows.h>
#endif

namespace {

constexpr char kUpdateUrl[] =
    "https://github.com/whquddn55/thuthi-browser/releases/latest/download/"
    "update.json";
// The other half is in signing/, see scripts/make-signing-keys.sh.
constexpr char kPublicKey[] = "rCciJW5uditkPTjZxKwAcWAxPG4g+NuZxJyhS0LrcZQ=";
constexpr int kFirstLookMs = 10 * 1000;
constexpr int kLookEveryMs = 6 * 60 * 60 * 1000;
constexpr qsizetype kMaxInfoSize = 1 << 20;
constexpr char kAgainSwitch[] = "--restore-tabs";

#if defined(Q_OS_WIN)
constexpr char kPlatform[] = "windows-x64";
constexpr char kProgram[] = "thuthi_browser_views.exe";
constexpr char kHelper[] = "thuthi_browser_update.exe";
#elif defined(Q_OS_MACOS)
#if defined(__aarch64__)
constexpr char kPlatform[] = "macos-arm64";
#else
constexpr char kPlatform[] = "macos-x64";
#endif
constexpr char kProgram[] = "Contents/MacOS/thuthi_browser_views";
#else
constexpr char kPlatform[] = "linux-x64";
constexpr char kProgram[] = "thuthi_browser_views";
#endif

// For the tests: another place and key.
QString UpdateUrl() {
  return qEnvironmentVariable("CB_UPDATE_URL", QLatin1String(kUpdateUrl));
}

QByteArray PublicKey() {
  const QByteArray other = qgetenv("CB_UPDATE_KEY");
  return QByteArray::fromBase64(other.isEmpty() ? QByteArray(kPublicKey)
                                                : other);
}

bool Enabled() {
#if defined(THB_SELF_UPDATE)
  return true;
#else
  return qEnvironmentVariableIsSet("CB_UPDATE_URL");
#endif
}

// One download. |begin| gets the status before the first data and says whether
// to go on; so does |data|.
class Transfer : public CefURLRequestClient {
 public:
  using Begin = std::function<bool(int)>;
  using Data = std::function<bool(const char*, qint64)>;
  using Done = std::function<void(bool)>;

  static CefRefPtr<CefURLRequest> start(const QString& url, qint64 offset,
                                        Begin begin, Data data, Done done) {
    CefRefPtr<CefRequest> request = CefRequest::Create();
    request->SetURL(url.toStdString());
    request->SetMethod("GET");
    // No cookies go along: that would take a flag.
    request->SetFlags(UR_FLAG_DISABLE_CACHE);
    if (offset > 0) {
      request->SetHeaderByName(
          "Range", "bytes=" + std::to_string(offset) + "-", true);
    }
    return CefURLRequest::Create(
        request, new Transfer(std::move(begin), std::move(data), std::move(done)),
        nullptr);
  }

  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    const bool fine = request->GetRequestStatus() == UR_SUCCESS &&
                      (begun_ || begins(request));
    done_(fine && !stopped_);
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {
  }
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data,
                      size_t size) override {
    if (stopped_) return;
    if ((!begun_ && !begins(request)) ||
        !data_(static_cast<const char*>(data), static_cast<qint64>(size))) {
      stopped_ = true;
      request->Cancel();
    }
  }
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&,
                          const CefString&,
                          CefRefPtr<CefAuthCallback>) override {
    return false;
  }

 private:
  Transfer(Begin begin, Data data, Done done)
      : begin_(std::move(begin)), data_(std::move(data)),
        done_(std::move(done)) {}

  bool begins(CefRefPtr<CefURLRequest> request) {
    begun_ = true;
    CefRefPtr<CefResponse> response = request->GetResponse();
    return begin_(response ? response->GetStatus() : 0);
  }

  Begin begin_;
  Data data_;
  Done done_;
  bool begun_ = false;
  bool stopped_ = false;

  IMPLEMENT_REFCOUNTING(Transfer);
};

// Runs in a thread of its own. Whether |program| ended well.
bool Run(const QString& program, const QStringList& arguments,
         const std::atomic<bool>& stop) {
  QProcess process;
  process.setStandardInputFile(QProcess::nullDevice());
  process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
  process.setStandardOutputFile(QProcess::nullDevice());
  process.start(program, arguments);
  while (!process.waitForFinished(200)) {
    if (process.state() == QProcess::NotRunning) return false;
    if (stop) {
      process.kill();
      process.waitForFinished(2000);
      return false;
    }
  }
  return process.exitStatus() == QProcess::NormalExit &&
         process.exitCode() == 0;
}

// Runs in a thread of its own. Checks |archive| and unpacks it as |into|.
// Empty when fine, else what is wrong.
QString Unpack(const QString& archive, const QByteArray& sha256,
               const QString& into, const std::atomic<bool>& stop) {
  QFile file(archive);
  if (!file.open(QIODevice::ReadOnly)) return QStringLiteral("받은 파일을 읽지 못했습니다");
  QCryptographicHash hash(QCryptographicHash::Sha256);
  while (!file.atEnd()) {
    if (stop) return QStringLiteral("멈췄습니다");
    const QByteArray piece = file.read(1 << 20);
    if (piece.isEmpty()) break;
    hash.addData(piece);
  }
  file.close();
  if (hash.result() != sha256) {
    QFile::remove(archive);
    return QStringLiteral("받은 파일이 올바르지 않아 쓰지 않았습니다");
  }

  const QString place = QFileInfo(into).path() + "/new";
  QDir(place).removeRecursively();
  QDir(into).removeRecursively();
  if (!QDir().mkpath(place)) return QStringLiteral("이 폴더에 쓸 수 없습니다");
#if defined(Q_OS_MACOS)
  const bool unpacked = Run("/usr/bin/ditto", {"-x", "-k", archive, place}, stop);
#elif defined(Q_OS_WIN)
  // Part of Windows since 2018. It also unpacks zip.
  const bool unpacked =
      Run(qEnvironmentVariable("SystemRoot", "C:\\Windows") +
              "\\System32\\tar.exe",
          {"-xf", QDir::toNativeSeparators(archive), "-C",
           QDir::toNativeSeparators(place)},
          stop);
#else
  const bool unpacked = Run("tar", {"-xf", archive, "-C", place}, stop);
#endif
  QString root;
  for (const QString& name :
       QDir(place).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot)) {
    if (QFileInfo::exists(place + "/" + name + "/" + kProgram)) {
      root = place + "/" + name;
    }
  }
  bool fine = unpacked && !root.isEmpty();
#if defined(Q_OS_MACOS)
  fine = fine && Run("/usr/bin/codesign",
                     {"--verify", "--deep", "--strict", root}, stop);
#endif
  fine = fine && QDir().rename(root, into);
  QDir(place).removeRecursively();
  if (!fine) {
    return QStringLiteral(
        "새 버전을 풀지 못했습니다. 디스크에 빈 공간이 있는지 확인해 주세요");
  }
#if defined(Q_OS_LINUX)
  // Without them it is a browser all the same, and tries again itself.
  Run("/bin/sh", {into + "/get-codecs.sh"}, stop);
#endif
  QFile::remove(archive);
  return QString();
}

#if !defined(Q_OS_WIN)
// Whether another browser runs from the same file, with a profile of its own.
// It would find the files of the next version where its own were. What is left
// of the processes of this one does no harm: they need no more files.
bool AnotherRuns(const QString& program) {
#if defined(Q_OS_MACOS)
  std::vector<pid_t> pids(
      static_cast<size_t>(std::max(0, proc_listallpids(nullptr, 0)) + 64));
  const int count = proc_listallpids(
      pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
  for (int i = 0; i < count; ++i) {
    char path[PROC_PIDPATHINFO_MAXSIZE];
    const pid_t pid = pids[static_cast<size_t>(i)];
    const int size = proc_pidpath(pid, path, sizeof(path));
    if (pid != getpid() && size > 0 && QString::fromUtf8(path, size) == program) {
      return true;
    }
  }
#else
  for (const QString& pid : QDir("/proc").entryList(QDir::Dirs)) {
    if (!pid.at(0).isDigit() || pid.toLongLong() == getpid() ||
        QFile::symLinkTarget("/proc/" + pid + "/exe") != program) {
      continue;
    }
    QFile line("/proc/" + pid + "/cmdline");
    if (line.open(QIODevice::ReadOnly) && !line.readAll().contains("--type=")) {
      return true;
    }
  }
#endif
  return false;
}

// Lets two folders change places, in one step where the disk can do that, so
// there is a browser at every moment.
bool Exchange(const QString& a, const QString& b) {
  const QByteArray from = QFile::encodeName(a);
  const QByteArray to = QFile::encodeName(b);
#if defined(Q_OS_MACOS)
  if (renamex_np(from.constData(), to.constData(), RENAME_SWAP) == 0) {
    return true;
  }
#elif defined(SYS_renameat2)
  constexpr unsigned kExchange = 2;  // RENAME_EXCHANGE
  if (syscall(SYS_renameat2, AT_FDCWD, from.constData(), AT_FDCWD,
              to.constData(), kExchange) == 0) {
    return true;
  }
#endif
  const QByteArray aside = to + ".old";
  if (rename(from.constData(), aside.constData()) != 0) return false;
  if (rename(to.constData(), from.constData()) != 0) {
    rename(aside.constData(), from.constData());
    return false;
  }
  return rename(aside.constData(), to.constData()) == 0;
}
#endif

// What this browser was started with, without the pages: those come back.
QStringList ArgumentsAgain() {
  QStringList arguments{kAgainSwitch};
  for (const QString& argument : QCoreApplication::arguments().mid(1)) {
    if (argument.startsWith("--") && !argument.startsWith("--open=") &&
        argument != "--private-window" && argument != "--new-window" &&
        argument != kAgainSwitch) {
      arguments += argument;
    }
  }
  return arguments;
}

}  // namespace

Updater* Updater::instance() {
  static Updater* instance = new Updater();
  return instance;
}

Updater::Updater() {
  QString program = QFileInfo(QCoreApplication::applicationFilePath())
                        .canonicalFilePath();
#if defined(Q_OS_MACOS)
  app_ = QDir::cleanPath(QFileInfo(program).path() + "/../..");
#else
  app_ = QFileInfo(program).path();
#endif
  const QFileInfo app(app_);
  folder_ = app.path() + "/." + app.fileName() + ".update";
}

QString Updater::staged() const {
  return folder_ + "/" + QFileInfo(app_).fileName();
}

bool Updater::foldersCanChange() const {
#if defined(Q_OS_MACOS)
  // Opened from the disk image, or not moved out of the downloads: macOS then
  // runs it from a place that only exists for this run.
  if (app_.startsWith("/Volumes/") || app_.contains("/AppTranslocation/")) {
    return false;
  }
#endif
  return QFileInfo(app_).isWritable() &&
         QFileInfo(QFileInfo(app_).path()).isWritable();
}

void Updater::set(const QString& state, const QString& error) {
  state_ = state;
  error_ = error;
  emit changed();
}

void Updater::start() {
  if (!Enabled() || state_ != "off") return;
  lock_ = std::make_unique<QLockFile>(
      QDir::tempPath() + "/thuthi-browser-update-" +
      QCryptographicHash::hash(app_.toUtf8(), QCryptographicHash::Sha256)
          .toHex()
          .left(16) +
      ".lock");
  lock_->setStaleLockTime(0);
  if (!lock_->tryLock(2000)) {
    lock_.reset();
    return;
  }
  state_ = "current";

#if defined(Q_OS_WIN)
  // What Windows shows in its list of programs, if the installer put it there.
  constexpr wchar_t kEntry[] =
      L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\"
      L"{8D0F5B7E-3C1B-4B0B-9C53-6E2B1B0E7A41}_is1";
  HKEY entry = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, kEntry, 0, KEY_SET_VALUE, &entry) ==
      ERROR_SUCCESS) {
    const std::wstring version = AppVersion().toStdWString();
    RegSetValueExW(entry, L"DisplayVersion", 0, REG_SZ,
                   reinterpret_cast<const BYTE*>(version.c_str()),
                   static_cast<DWORD>((version.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(entry);
  }
#endif

  QFile ready(folder_ + "/ready.json");
  if (ready.open(QIODevice::ReadOnly)) {
    staged_version_ = QJsonDocument::fromJson(ready.readAll())
                          .object()
                          .value("version")
                          .toString();
    ready.close();
  }
  if (IsLaterVersion(staged_version_, AppVersion()) &&
      QFileInfo::exists(staged() + "/" + kProgram)) {
    next_.version = staged_version_;
    state_ = "ready";
  } else if (QFileInfo::exists(folder_)) {
    // The version before this one. What was fetched of the next one stays.
    staged_version_.clear();
    ready.remove();
    worker_ = QThread::create([old = staged(), folder = folder_]() {
      QDir(old).removeRecursively();
      QDir(folder + "/new").removeRecursively();
#if defined(Q_OS_WIN)
      QFile::remove(folder + "/" + kHelper);
#endif
      QDir().rmdir(folder);
    });
    connect(worker_, &QThread::finished, this, [this]() {
      worker_->deleteLater();
      worker_ = nullptr;
    });
    worker_->start(QThread::LowPriority);
  }

  auto* timer = new QTimer(this);
  timer->setTimerType(Qt::VeryCoarseTimer);
  connect(timer, &QTimer::timeout, this, [this]() { look(false); });
  bool set = false;
  const int every = qEnvironmentVariableIntValue("CB_UPDATE_EVERY_MS", &set);
  timer->start(set ? every : kLookEveryMs);
  QTimer::singleShot(qEnvironmentVariableIsSet("CB_UPDATE_URL") ? 300
                                                                : kFirstLookMs,
                     this, [this]() { look(false); });
  emit changed();
}

void Updater::setAutomatic(bool automatic) {
  const bool turned_on = automatic && !automatic_;
  automatic_ = automatic;
  if (turned_on && state_ == "found") fetch();
}

void Updater::check() {
  if (ready()) return;
  asked_ = true;
  look(true);
}

QJsonObject Updater::json() const {
  QJsonObject o;
  o["state"] = state_;
  o["version"] = AppVersion();
  if (!next_.version.isEmpty()) o["next"] = next_.version;
  if (state_ == "loading") o["percent"] = percent_;
  if (!error_.isEmpty()) o["error"] = error_;
  o["page"] = next_.page.isEmpty()
                  ? "https://github.com/whquddn55/thuthi-browser/releases/latest"
                  : next_.page;
  if (checked_) o["checked"] = static_cast<double>(checked_);
  return o;
}

void Updater::look(bool asked) {
  if (state_ == "off" || state_ == "checking" || state_ == "loading" ||
      state_ == "preparing") {
    return;
  }
  if (worker_) {  // still clearing up after the last update
    QTimer::singleShot(500, this, [this, asked]() { look(asked); });
    return;
  }
  const bool was_ready = ready();
  if (!was_ready) set("checking");
  auto text = std::make_shared<QByteArray>();
  transfer_ = Transfer::start(
      UpdateUrl(), 0, [](int status) { return status == 200; },
      [text](const char* data, qint64 size) {
        text->append(data, size);
        return text->size() <= kMaxInfoSize;
      },
      [this, text, asked](bool fine) {
        transfer_ = nullptr;
        if (fine) return found(*text);
        if (ready()) return;
        asked_ = asked;
        failed(QStringLiteral(
            "새 버전이 있는지 확인하지 못했습니다. 인터넷 연결을 확인해 주세요"));
      });
}

void Updater::failed(const QString& error) {
  qWarning("update: %s", qPrintable(error));
  // Nobody waits for it, and the next look comes by itself.
  if (!asked_) {
    set(IsLaterVersion(next_.version, AppVersion()) ? "found" : "current");
    return;
  }
  asked_ = false;
  set("failed", error);
}

void Updater::found(const QByteArray& text) {
  const QString broken =
      QStringLiteral("새 버전의 정보가 올바르지 않아 쓰지 않았습니다");
  const QJsonObject sealed = QJsonDocument::fromJson(text).object();
  const QByteArray data = sealed.value("data").toString().toUtf8();
  const QByteArray signature =
      QByteArray::fromBase64(sealed.value("signature").toString().toLatin1());
  const QByteArray key = PublicKey();
  if (signature.size() != 64 || key.size() != 32 ||
      crypto_ed25519_check(
          reinterpret_cast<const uint8_t*>(signature.constData()),
          reinterpret_cast<const uint8_t*>(key.constData()),
          reinterpret_cast<const uint8_t*>(data.constData()),
          static_cast<size_t>(data.size())) != 0) {
    if (!ready()) failed(broken);
    return;
  }
  const QJsonObject info = QJsonDocument::fromJson(data).object();
  const QJsonObject file =
      info.value("files").toObject().value(kPlatform).toObject();
  Next next;
  next.version = info.value("version").toString();
  next.page = info.value("page").toString();
  next.url = file.value("url").toString();
  next.size = static_cast<qint64>(file.value("size").toDouble());
  next.sha256 = QByteArray::fromHex(file.value("sha256").toString().toLatin1());
  checked_ = QDateTime::currentMSecsSinceEpoch();

  if (!IsLaterVersion(next.version,
                      ready() ? staged_version_ : AppVersion())) {
    asked_ = false;
    if (ready()) {
      next_.page = next.page;
      emit changed();
    } else {
      set("current");
    }
    return;
  }
  if (next.url.isEmpty() || next.size <= 0 || next.sha256.size() != 32) {
    if (!ready()) failed(broken);
    return;
  }
  next_ = next;
  if (!foldersCanChange()) {
    asked_ = false;
    set("manual");
  } else if (automatic_ || asked_) {
    state_ = "found";
    fetch();
  } else {
    set("found");
  }
}

void Updater::fetch() {
  if (state_ != "found" && state_ != "failed") return;
  if (next_.url.isEmpty()) return look(true);
  // Something older may have been ready.
  staged_version_.clear();
  QFile::remove(folder_ + "/ready.json");
  if (!QDir().mkpath(folder_)) {
    return failed(QStringLiteral("이 폴더에 쓸 수 없습니다"));
  }
  // The download, and what is in it.
  if (QStorageInfo(folder_).bytesAvailable() < next_.size * 4) {
    asked_ = true;
    return failed(QStringLiteral("디스크에 빈 공간이 모자랍니다"));
  }
  const QString name = next_.sha256.toHex().left(16) + ".part";
  for (const QString& other :
       QDir(folder_).entryList({"*.part"}, QDir::Files)) {
    if (other != name) QFile::remove(folder_ + "/" + other);
  }
  file_.setFileName(folder_ + "/" + name);
  if (!file_.open(QIODevice::WriteOnly | QIODevice::Append)) {
    return failed(QStringLiteral("이 폴더에 쓸 수 없습니다"));
  }
  if (file_.size() >= next_.size) {
    if (file_.size() == next_.size) {
      file_.close();
      return prepare();
    }
    file_.resize(0);
  }
  percent_ = static_cast<int>(file_.size() * 100 / next_.size);
  set("loading");
  transfer_ = Transfer::start(
      next_.url, file_.size(),
      [this](int status) {
        // The server may not know how to go on in the middle.
        if (status == 200) file_.resize(0);
        return status == 200 || status == 206;
      },
      [this](const char* data, qint64 size) {
        if (file_.size() + size > next_.size ||
            file_.write(data, size) != size) {
          return false;
        }
        const int percent = static_cast<int>(file_.size() * 100 / next_.size);
        if (percent != percent_) {
          percent_ = percent;
          emit changed();
        }
        return true;
      },
      [this](bool fine) {
        transfer_ = nullptr;
        fine = file_.flush() && fine && file_.size() == next_.size;
        file_.close();
        if (fine) return prepare();
        failed(QStringLiteral("새 버전을 받지 못했습니다. 다시 하면 이어서 받습니다"));
      });
}

void Updater::prepare() {
  set("preparing");
  const auto error = std::make_shared<QString>();
  worker_ = QThread::create([this, error, archive = file_.fileName(),
                             sha256 = next_.sha256, into = staged()]() {
    *error = Unpack(archive, sha256, into, stop_);
  });
  connect(worker_, &QThread::finished, this, [this, error]() {
    worker_->deleteLater();
    worker_ = nullptr;
    if (!error->isEmpty()) return failed(*error);
    QSaveFile ready(folder_ + "/ready.json");
    ready.open(QIODevice::WriteOnly);
    ready.write(
        QJsonDocument(QJsonObject{{"version", next_.version}}).toJson());
    if (!ready.commit()) {
      return failed(QStringLiteral("이 폴더에 쓸 수 없습니다"));
    }
    staged_version_ = next_.version;
    asked_ = false;
    set("ready");
  });
  worker_->start(QThread::LowPriority);
}

void Updater::shutdown() {
  stop_ = true;
  if (transfer_) transfer_->Cancel();
  transfer_ = nullptr;
  if (worker_) worker_->wait();
}

void Updater::finish() {
  if (state_ == "off") return;
  const QString directory = QDir::currentPath();
  const QStringList arguments = ArgumentsAgain();
  const bool changes = ready() && foldersCanChange();

#if defined(Q_OS_WIN)
  // Windows does not let go of the files of a running program. A small one
  // outside of both folders waits for the end of this one.
  if (!changes && !open_again_) return;
  const QString helper = folder_ + "/" + kHelper;
  QFile::remove(helper);
  lock_.reset();
  if (!QFile::copy(app_ + "/" + kHelper, helper)) return;
  QStringList order{
      QString::number(QCoreApplication::applicationPid()),
      QDir::toNativeSeparators(app_), QDir::toNativeSeparators(staged()),
      QDir::toNativeSeparators(folder_ + "/ready.json"),
      open_again_ ? kProgram : "-"};
  QProcess::startDetached(helper, order + arguments, folder_);
#else
  if (changes) {
    if (!AnotherRuns(app_ + "/" + kProgram)) {
#if defined(Q_OS_MACOS)
      GiveCookieKeyTo((staged() + "/" + kProgram).toStdString());
#endif
      QFile::remove(folder_ + "/ready.json");
      if (!Exchange(app_, staged())) {
        qWarning("update: the folders cannot change places");
        QFile again(folder_ + "/ready.json");
        if (again.open(QIODevice::WriteOnly)) {
          again.write(QJsonDocument(QJsonObject{{"version", staged_version_}})
                          .toJson());
        }
      }
    } else {
      qWarning("update: another browser runs from the same folder");
    }
  }
  lock_.reset();
  if (!open_again_) return;
#if defined(Q_OS_MACOS)
  // By way of `open`: started by a program, it would be that program to macOS
  // when it comes to what is allowed.
  QStringList order{"-n", app_};
  for (const QString& variable : QProcess::systemEnvironment()) {
    if (variable.startsWith("CB_")) order += {"--env", variable};
  }
  QProcess::startDetached("/usr/bin/open",
                          order + QStringList{"--args"} + arguments, directory);
#else
  QProcess::startDetached(app_ + "/" + kProgram, arguments, directory);
#endif
#endif
}
