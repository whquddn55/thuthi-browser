#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <functional>
#include <memory>
#include <optional>

struct Login {
  QString origin;  // "https://example.com", never anything wider
  QString user;
  qint64 used = 0;
  QByteArray sealed;  // the password, encrypted on its own
};

// One that comes from elsewhere.
struct NewLogin {
  QString origin;
  QString user;
  QString password;
  qint64 changed = 0;  // 0 when it is not known
};

// A key in memory that other processes cannot read, and that is neither
// swapped out nor part of a crash dump, as far as the system can do that.
class SecretKey {
 public:
  static constexpr size_t kSize = 32;
  SecretKey();
  ~SecretKey();
  SecretKey(const SecretKey&) = delete;
  SecretKey& operator=(const SecretKey&) = delete;
  uint8_t* data() { return data_; }
  const uint8_t* data() const { return data_; }

 private:
  uint8_t* data_ = nullptr;
  size_t mapped_ = 0;
};

// Passwords the user chose to keep, in thuthi-vault.json.
//
// All of it, down to the names of the sites, is encrypted with a random key.
// That key is in the file as well, encrypted with one that Argon2id makes from
// the password of the vault. Nothing that opens the vault is stored anywhere:
// who gets hold of the file has to guess the password, at 256 MiB of memory a
// guess. While the vault is open the key is in protected memory and every
// password stays encrypted until it is used.
class Vault : public QObject {
  Q_OBJECT

 public:
  enum class State { kNone, kLocked, kOpen };

  static Vault* instance();

  State state() const;
  // There is a file, but it cannot be read. A new vault puts it aside.
  bool damaged() const { return damaged_; }
  // Working out a key takes a second; until then further requests fail.
  bool busy() const { return busy_; }
  using Done = std::function<void(bool ok)>;
  void create(const QString& password, Done done);
  void unlock(const QString& password, Done done);
  void changePassword(const QString& old_password, const QString& new_password,
                      Done done);
  void lock();
  // Deletes the vault. For when its password is forgotten.
  void destroy();
  // Whether the password was given a moment ago.
  bool justVerified() const;
  // Why a password will not do for a vault, or nothing.
  static QString weakness(const QString& password);
  // Locks after that many minutes without use; 0 is never.
  void setLockAfter(int minutes) { lock_after_ = minutes; }
  // Lets a key that is being worked out finish.
  void shutdown();

  // Whether passwords for |origin| are kept at all: only where nobody on the
  // way can read or change the page.
  static bool accepts(const QString& origin);

  // The rest is for an open vault, and does nothing with a locked one.
  const QList<Login>& logins() const { return logins_; }
  QList<Login> loginsFor(const QString& origin) const;  // last used first
  std::optional<QString> password(const QString& origin,
                                  const QString& user) const;
  bool save(const QString& origin, const QString& user,
            const QString& password);
  // Many at once. Of two for the same user the one that was changed last stays.
  // Returns how many are new or were replaced, or nothing if it went wrong.
  std::optional<int> saveAll(const QList<NewLogin>& logins);
  bool remove(const QString& origin, const QString& user);
  void noteUse(const QString& origin, const QString& user);

  // Sites the user does not want to be asked about.
  const QStringList& never() const { return never_; }
  void setNever(const QString& origin, bool never);

 signals:
  void changed();

 private:
  Vault();
  // Gives |then| the key that |kdf| makes of |password|, on the main thread.
  void deriveKey(const QJsonObject& kdf, const QString& password,
                 std::function<void(std::shared_ptr<SecretKey>)> then);
  bool openKey(const SecretKey& password_key);
  void sealKey(const SecretKey& password_key, const QJsonObject& kdf);
  bool changeKeys(const SecretKey& password_key, const QJsonObject& kdf);
  void lockIfUnused();
  bool readContent();
  bool write();
  void touch();
  Login* find(const QString& origin, const QString& user);

  QJsonObject file_;  // as it is on disk; empty without a vault
  std::unique_ptr<SecretKey> key_;  // while open
  QList<Login> logins_;
  QStringList never_;
  bool busy_ = false;
  bool damaged_ = false;
  int lock_after_ = 15;
  qint64 last_use_ = 0;
  qint64 verified_ = 0;
  QTimer lock_timer_;
  class QThread* worker_ = nullptr;
};
