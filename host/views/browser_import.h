#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <functional>

#include "include/cef_cookie.h"
#include "user_data.h"
#include "vault.h"

// What the user brings along from another browser: favorites, history, saved
// passwords and the cookies that keep them logged in. Only when they press the
// button for it, and nothing in the files of the other browser is changed.

// A profile of another browser on this computer.
struct ImportSource {
  QString id;      // the folder of the profile
  QString name;    // "Microsoft Edge (개인)"
  QString browser;  // "Microsoft Edge"
};
QList<ImportSource> FindImportSources();

// A cookie and an address it may be set from.
struct ImportedCookie {
  QString url;
  CefCookie cookie;
};

struct Imported {
  QList<Visit> visits;  // newest first
  QList<NewLogin> logins;
  QList<ImportedCookie> cookies;
  // Those that only the other browser itself can decrypt.
  int locked_logins = 0;
  int locked_cookies = 0;
  // Files that could not be read, because the other browser has them open.
  bool in_use = false;
};

// Reads what is asked for out of |source|. Takes a while, and the system may
// ask the user for the key of the other browser: not for the main thread.
Imported ReadBrowser(const ImportSource& source, bool visits, bool logins,
                     bool cookies);

// Gives the profile of the user |cookies|, and |done| the number of sites that
// they are of. What it had of the same name goes.
void KeepCookies(const QList<ImportedCookie>& cookies,
                 std::function<void(int sites)> done);

// Both give items whose ids and parents refer to each other; see
// UserData::importFavorites().
QList<Favorite> ReadChromiumBookmarks(const QString& profile);
// The file every browser exports to and imports from.
QList<Favorite> ReadBookmarksHtml(const QString& path);
// The file every browser exports passwords to.
QList<NewLogin> ReadPasswordsCsv(const QByteArray& text);
