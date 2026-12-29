#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <optional>

// How another Chromium browser encrypts the passwords and cookies of its user.
// The key belongs to the user and is kept by the system: in the keyring, the
// keychain, or with the account of Windows. Reading it there is what that
// system allows, and may make it ask the user.
class SafeStorage {
 public:
  // |browser| is a name out of FindImportSources(), |user_data| its folder.
  SafeStorage(const QString& browser, const QString& user_data);

  // One answer for each of |sealed|. Nothing for what is not ours to read:
  // since 2024 browsers on Windows let the system give their key to nobody but
  // themselves.
  QList<std::optional<QByteArray>> decrypt(const QList<QByteArray>& sealed) const;

 private:
  QList<QByteArray> keys_;
};
