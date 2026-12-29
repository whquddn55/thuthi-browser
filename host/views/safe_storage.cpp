#include "safe_storage.h"

#include <QCryptographicHash>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPasswordDigestor>
#include <array>
#include <cstring>

#if defined(Q_OS_WIN)
#include <windows.h>
#include <bcrypt.h>
#include <dpapi.h>
#elif defined(Q_OS_MACOS)
#include "mac/cookie_key.h"
#else
#include <dlfcn.h>
#endif

namespace {

#if defined(Q_OS_WIN)

QByteArray AccountKey(const QString& user_data) {
  QFile file(user_data + "/Local State");
  if (!file.open(QIODevice::ReadOnly)) return QByteArray();
  QByteArray sealed = QByteArray::fromBase64(
      QJsonDocument::fromJson(file.readAll())
          .object()["os_crypt"]
          .toObject()["encrypted_key"]
          .toString()
          .toLatin1());
  if (!sealed.startsWith("DPAPI")) return QByteArray();
  sealed.remove(0, 5);
  DATA_BLOB in = {static_cast<DWORD>(sealed.size()),
                  reinterpret_cast<BYTE*>(sealed.data())};
  DATA_BLOB out = {};
  if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, 0, &out)) {
    return QByteArray();
  }
  const QByteArray key(reinterpret_cast<const char*>(out.pbData),
                       static_cast<qsizetype>(out.cbData));
  SecureZeroMemory(out.pbData, out.cbData);
  LocalFree(out.pbData);
  return key;
}

// AES-256-GCM: a nonce of 12 bytes, the text, a tag of 16.
std::optional<QByteArray> Open(const QByteArray& key, const QByteArray& sealed) {
  constexpr int kNonce = 12, kTag = 16;
  if (key.size() != 32 || sealed.size() < kNonce + kTag) return std::nullopt;
  BCRYPT_ALG_HANDLE algorithm = nullptr;
  BCRYPT_KEY_HANDLE handle = nullptr;
  std::optional<QByteArray> plain;
  if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_AES_ALGORITHM, nullptr,
                                  0) != 0) {
    return plain;
  }
  auto* bytes = reinterpret_cast<UCHAR*>(const_cast<char*>(sealed.constData()));
  const auto size = static_cast<ULONG>(sealed.size() - kNonce - kTag);
  if (BCryptSetProperty(algorithm, BCRYPT_CHAINING_MODE,
                        reinterpret_cast<PUCHAR>(
                            const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
                        sizeof(BCRYPT_CHAIN_MODE_GCM), 0) == 0 &&
      BCryptGenerateSymmetricKey(
          algorithm, &handle, nullptr, 0,
          reinterpret_cast<PUCHAR>(const_cast<char*>(key.constData())),
          static_cast<ULONG>(key.size()), 0) == 0) {
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = bytes;
    info.cbNonce = kNonce;
    info.pbTag = bytes + kNonce + size;
    info.cbTag = kTag;
    QByteArray text(static_cast<qsizetype>(size) + 1, Qt::Uninitialized);
    ULONG written = 0;
    if (BCryptDecrypt(handle, bytes + kNonce, size, &info, nullptr, 0,
                      reinterpret_cast<PUCHAR>(text.data()), size, &written,
                      0) == 0) {
      text.truncate(static_cast<qsizetype>(written));
      plain = text;
    }
  }
  if (handle) BCryptDestroyKey(handle);
  BCryptCloseAlgorithmProvider(algorithm, 0);
  return plain;
}

#else  // Linux and macOS

// AES-128 backwards, block by block. Only ever for what is already on this
// computer, so its timing tells nobody anything.
class Aes128 {
 public:
  explicit Aes128(const QByteArray& key) {
    // The table of the cipher, worked out instead of written down.
    uint8_t p = 1, q = 1;
    do {
      p = static_cast<uint8_t>(p ^ Twice(p));
      q ^= static_cast<uint8_t>(q << 1);
      q ^= static_cast<uint8_t>(q << 2);
      q ^= static_cast<uint8_t>(q << 4);
      if (q & 0x80) q ^= 0x09;
      const auto turn = [q](int n) { return (q << n) | (q >> (8 - n)); };
      box_[p] = static_cast<uint8_t>(
          (q ^ turn(1) ^ turn(2) ^ turn(3) ^ turn(4)) ^ 0x63);
    } while (p != 1);
    box_[0] = 0x63;
    for (int i = 0; i < 256; ++i) back_[box_[i]] = static_cast<uint8_t>(i);

    std::memcpy(keys_.data(), key.constData(), 16);
    uint8_t round = 1;
    for (size_t i = 16; i < keys_.size(); i += 4) {
      uint8_t word[4];
      std::memcpy(word, &keys_[i - 4], 4);
      if (i % 16 == 0) {
        const uint8_t first = word[0];
        word[0] = box_[word[1]] ^ round;
        word[1] = box_[word[2]];
        word[2] = box_[word[3]];
        word[3] = box_[first];
        round = Twice(round);
      }
      for (size_t k = 0; k < 4; ++k) keys_[i + k] = keys_[i + k - 16] ^ word[k];
    }
  }

  void decrypt(uint8_t* block) const {
    addKey(block, 10);
    for (int round = 9; round >= 0; --round) {
      uint8_t old[16];
      std::memcpy(old, block, 16);
      for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
          block[((column + row) % 4) * 4 + row] = back_[old[column * 4 + row]];
        }
      }
      addKey(block, round);
      if (round == 0) break;
      for (uint8_t* c = block; c < block + 16; c += 4) {
        const uint8_t a = c[0], b = c[1], d = c[2], e = c[3];
        c[0] = Times(a, 14) ^ Times(b, 11) ^ Times(d, 13) ^ Times(e, 9);
        c[1] = Times(a, 9) ^ Times(b, 14) ^ Times(d, 11) ^ Times(e, 13);
        c[2] = Times(a, 13) ^ Times(b, 9) ^ Times(d, 14) ^ Times(e, 11);
        c[3] = Times(a, 11) ^ Times(b, 13) ^ Times(d, 9) ^ Times(e, 14);
      }
    }
  }

 private:
  static uint8_t Twice(uint8_t x) {
    return static_cast<uint8_t>((x << 1) ^ (x & 0x80 ? 0x1b : 0));
  }
  static uint8_t Times(uint8_t x, int by) {
    uint8_t sum = 0;
    for (; by; by >>= 1, x = Twice(x)) {
      if (by & 1) sum ^= x;
    }
    return sum;
  }
  void addKey(uint8_t* block, int round) const {
    for (size_t i = 0; i < 16; ++i) {
      block[i] ^= keys_[static_cast<size_t>(round) * 16 + i];
    }
  }

  std::array<uint8_t, 256> box_;
  std::array<uint8_t, 256> back_;
  std::array<uint8_t, 176> keys_;
};

// AES-128-CBC, begun with a block of spaces and filled up as in PKCS #7.
std::optional<QByteArray> Open(const QByteArray& key, const QByteArray& sealed) {
  if (key.size() != 16 || sealed.isEmpty() || sealed.size() % 16) {
    return std::nullopt;
  }
  const Aes128 aes(key);
  QByteArray plain = sealed;
  auto* out = reinterpret_cast<uint8_t*>(plain.data());
  for (qsizetype at = 0; at < plain.size(); at += 16) {
    aes.decrypt(out + at);
    for (qsizetype i = 0; i < 16; ++i) {
      out[at + i] ^= at ? static_cast<uint8_t>(sealed[at - 16 + i]) : ' ';
    }
  }
  const int filled = static_cast<uint8_t>(plain.back());
  if (filled < 1 || filled > 16) return std::nullopt;
  for (int i = 1; i <= filled; ++i) {
    if (plain[plain.size() - i] != plain.back()) return std::nullopt;
  }
  plain.chop(filled);
  return plain;
}

QByteArray FromPassword(const QByteArray& password) {
#if defined(Q_OS_MACOS)
  constexpr int kTurns = 1003;
#else
  constexpr int kTurns = 1;
#endif
  return QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha1, password,
                                            "saltysalt", kTurns, 16);
}

#if !defined(Q_OS_MACOS)
// What each of them calls itself in the keyring. Edge kept the name of the
// browser it is made from, so all are tried.
constexpr const char* kKeyringNames[] = {
    "chromium", "chrome", "microsoft-edge", "msedge", "brave",
    "vivaldi",  "opera",  "whale",          "naver-whale"};

// The keyring by way of libsecret, as Chromium itself does it: loaded when it
// is there, instead of being needed to start.
QList<QByteArray> KeyringPasswords() {
  struct Schema {
    const char* name;
    int flags;
    struct {
      const char* name;
      int type;
    } attributes[32];
    int reserved;
    void* reserved_too[7];
  };
  using Lookup = char* (*)(const Schema*, void*, void**, ...);
  using Free = void (*)(char*);
  QList<QByteArray> found;
  void* library = dlopen("libsecret-1.so.0", RTLD_NOW | RTLD_LOCAL);
  if (!library) return found;
  const auto lookup =
      reinterpret_cast<Lookup>(dlsym(library, "secret_password_lookup_sync"));
  const auto release =
      reinterpret_cast<Free>(dlsym(library, "secret_password_free"));
  if (!lookup || !release) return found;
  static const Schema schema = {"chrome_libsecret_os_crypt_password_v2",
                                0,
                                {{"application", 0}, {nullptr, 0}},
                                0,
                                {}};
  for (const char* name : kKeyringNames) {
    // Who asks may say no, or there may be no keyring: then it stays locked.
    if (char* password = lookup(&schema, nullptr, nullptr, "application", name,
                                static_cast<const char*>(nullptr))) {
      found.append(password);
      release(password);
    }
  }
  return found;  // the library stays: it has threads of its own
}
#endif

#endif

}  // namespace

SafeStorage::SafeStorage(const QString& browser, const QString& user_data) {
#if defined(Q_OS_WIN)
  keys_.append(AccountKey(user_data));
#elif defined(Q_OS_MACOS)
  QString name = browser;
  if (name.startsWith("Google ")) name.remove(0, 7);
  if (name == QStringLiteral("네이버 웨일")) name = "Whale";
  const QByteArray password =
      QByteArray::fromStdString(KeyOfOtherBrowser(name.toStdString()));
  if (!password.isEmpty()) keys_.append(FromPassword(password));
#else
  for (const QByteArray& password : KeyringPasswords()) {
    keys_.append(FromPassword(password));
  }
  // Without a keyring they only hide it a little.
  keys_.append(FromPassword("peanuts"));
  keys_.append(FromPassword(QByteArray()));
#endif
}

QList<std::optional<QByteArray>> SafeStorage::decrypt(
    const QList<QByteArray>& sealed) const {
  QList<std::optional<QByteArray>> plain(sealed.size());
  for (const char* kind : {"v10", "v11"}) {
    // A wrong key now and then opens something by chance. The right one opens
    // nearly everything.
    QHash<qsizetype, QByteArray> most;
    qsizetype all = 0;
    for (const QByteArray& key : keys_) {
      QHash<qsizetype, QByteArray> opened;
      all = 0;
      for (qsizetype i = 0; i < sealed.size(); ++i) {
        if (!sealed.at(i).startsWith(kind)) continue;
        ++all;
        if (auto text = Open(key, sealed.at(i).mid(3))) opened.insert(i, *text);
      }
      if (opened.size() > most.size()) most = opened;
    }
    if (most.size() * 2 <= all) continue;
    for (auto it = most.cbegin(); it != most.cend(); ++it) {
      plain[it.key()] = it.value();
    }
  }
  return plain;
}
