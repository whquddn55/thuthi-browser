#pragma once

#include <QByteArray>
#include <QFile>
#include <QJsonObject>
#include <QLockFile>
#include <QObject>
#include <QString>
#include <atomic>
#include <memory>

#include "include/cef_urlrequest.h"

// Keeps the browser up to date.
//
// Looks at the latest release on GitHub, fetches it in the background and
// unpacks it next to the browser. The folders change places after the browser
// has ended, so nothing changes under a running one.
//
// What the user allowed the browser stays: the systems remember it for a place
// (the firewall of Windows, AppArmor) or for a signature (macOS). So the new
// version goes exactly where the old one was, and the Mac app is always signed
// with the same certificate. See also mac/cookie_key.h.
//
// update.json: {"data": "<JSON text>", "signature": "<base64>"}. The signature
// is Ed25519 over the bytes of data, made with a key that is not on GitHub
// (scripts/release.sh). data: {"version", "page", "files": {"linux-x64":
// {"url", "size", "sha256"}, ...}}.
class Updater : public QObject {
  Q_OBJECT

 public:
  static Updater* instance();

  // Only what was packaged for a release updates itself. A browser somebody
  // built in a folder of their own is left alone.
  void start();
  // The user wants to know now.
  void check();
  // Fetches what was found; for those who do not want it by itself.
  void fetch();
  void setAutomatic(bool automatic);

  // {state, version, next, percent, error, page, checked}. The states: off, current,
  // checking, found, manual (found, but this folder cannot be changed),
  // loading, preparing, ready, failed.
  QJsonObject json() const;
  bool ready() const { return state_ == "ready"; }
  // Opens again after the browser has ended. The caller ends it.
  void openAgain() { open_again_ = true; }

  // Stops what is going on, before CEF ends.
  void shutdown();
  // The last thing the browser does.
  void finish();

 signals:
  void changed();

 private:
  struct Next {
    QString version;
    QString page;
    QString url;
    qint64 size = 0;
    QByteArray sha256;
  };

  Updater();
  void set(const QString& state, const QString& error = QString());
  void look(bool asked);
  void found(const QByteArray& text);
  void failed(const QString& error);
  void prepare();
  // The new version, once it is unpacked. After the change it is the old one.
  QString staged() const;
  bool foldersCanChange() const;

  QString state_ = "off";
  QString error_;
  int percent_ = 0;
  Next next_;
  QString staged_version_;
  bool automatic_ = true;
  bool asked_ = false;  // so failing is said
  qint64 checked_ = 0;
  bool open_again_ = false;
  QString app_;     // what is replaced: the folder, or the .app
  QString folder_;  // where the next version is prepared, next to it
  // Only one browser at a time prepares an update of the same folder.
  std::unique_ptr<QLockFile> lock_;
  QFile file_;
  CefRefPtr<CefURLRequest> transfer_;
  class QThread* worker_ = nullptr;
  std::atomic<bool> stop_{false};
};
