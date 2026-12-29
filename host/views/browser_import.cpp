#include "browser_import.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>
#include <functional>
#include <memory>

#include "app.h"
#include "safe_storage.h"
#include "site_data.h"
#include "sqlite3.h"

namespace {

QJsonObject ReadObject(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return QJsonObject();
  return QJsonDocument::fromJson(file.readAll()).object();
}

struct KnownBrowser {
  const char* name;
  QStringList dirs;
};

QList<KnownBrowser> KnownBrowsers() {
#if defined(Q_OS_WIN)
  const QString local =
      QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA")) + "/";
  const QString roaming =
      QDir::fromNativeSeparators(qEnvironmentVariable("APPDATA")) + "/";
  return {
      {"Google Chrome", {local + "Google/Chrome/User Data"}},
      {"Microsoft Edge", {local + "Microsoft/Edge/User Data"}},
      {"네이버 웨일", {local + "Naver/Naver Whale/User Data"}},
      {"Brave", {local + "BraveSoftware/Brave-Browser/User Data"}},
      {"Vivaldi", {local + "Vivaldi/User Data"}},
      {"Opera", {roaming + "Opera Software/Opera Stable"}},
      {"Chromium", {local + "Chromium/User Data"}},
  };
#elif defined(Q_OS_MACOS)
  const QString support = QDir::homePath() + "/Library/Application Support/";
  return {
      {"Google Chrome", {support + "Google/Chrome"}},
      {"Microsoft Edge", {support + "Microsoft Edge"}},
      {"네이버 웨일", {support + "Naver/Whale"}},
      {"Brave", {support + "BraveSoftware/Brave-Browser"}},
      {"Vivaldi", {support + "Vivaldi"}},
      {"Opera", {support + "com.operasoftware.Opera"}},
      {"Chromium", {support + "Chromium"}},
  };
#else
  const QString config =
      QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
      "/";
  const QString flatpak = QDir::homePath() + "/.var/app/";
  const QString snap = QDir::homePath() + "/snap/";
  return {
      {"Google Chrome",
       {config + "google-chrome",
        flatpak + "com.google.Chrome/config/google-chrome"}},
      {"Microsoft Edge",
       {config + "microsoft-edge",
        flatpak + "com.microsoft.Edge/config/microsoft-edge"}},
      {"네이버 웨일", {config + "naver-whale"}},
      {"Brave",
       {config + "BraveSoftware/Brave-Browser",
        flatpak + "com.brave.Browser/config/BraveSoftware/Brave-Browser"}},
      {"Vivaldi", {config + "vivaldi"}},
      {"Opera", {config + "opera"}},
      {"Chromium",
       {config + "chromium", snap + "chromium/common/chromium",
        flatpak + "org.chromium.Chromium/config/chromium"}},
  };
#endif
}

void AddNodes(const QJsonArray& nodes, int parent, int& next_id,
              QList<Favorite>& into) {
  for (const QJsonValue& value : nodes) {
    const QJsonObject node = value.toObject();
    Favorite item;
    item.id = next_id++;
    item.parent = parent;
    item.title = node["name"].toString();
    item.folder = node["type"].toString() == "folder";
    if (item.folder) {
      into.append(item);
      AddNodes(node["children"].toArray(), item.id, next_id, into);
      continue;
    }
    item.url = node["url"].toString();
    if (item.url.isEmpty()) continue;
    if (item.title.isEmpty()) item.title = item.url;
    into.append(item);
  }
}

QString Unescape(QString text) {
  static const QRegularExpression number("&#(x?)([0-9a-fA-F]+);");
  for (auto m = number.match(text); m.hasMatch(); m = number.match(text)) {
    const char32_t code =
        m.captured(2).toUInt(nullptr, m.captured(1).isEmpty() ? 10 : 16);
    text.replace(m.capturedStart(), m.capturedLength(),
                 code > 0 && code < 0x110000 ? QString::fromUcs4(&code, 1)
                                             : QString());
  }
  return text.replace("&lt;", "<")
      .replace("&gt;", ">")
      .replace("&quot;", "\"")
      .replace("&apos;", "'")
      .replace("&nbsp;", " ")
      .replace("&amp;", "&");
}

// ---- their databases

// A copy of a database, since the other browser may be running. That it was
// written to in the meantime shows in its size or time.
class Database {
 public:
  Database(const QString& path, bool& in_use) {
    if (!QFile::exists(path) || !folder_.isValid()) return;
    const QString copy = folder_.filePath("copy");
    const auto state = [&path]() {
      const QFileInfo info(path);
      const QFileInfo journal(path + "-journal");
      return QList<qint64>{info.size(), info.lastModified().toMSecsSinceEpoch(),
                           journal.size(),
                           journal.lastModified().toMSecsSinceEpoch()};
    };
    for (int left = 4; left > 0 && !db_; --left) {
      const QList<qint64> before = state();
      bool copied = false;
      for (const char* part : {"", "-journal", "-wal"}) {
        QFile::remove(copy + part);
        const bool ok = QFile::copy(path + part, copy + part);
        if (!*part) copied = ok;
      }
      if (!copied) break;
      if (state() != before && left > 1) continue;
      QFile::setPermissions(copy, QFile::ReadOwner | QFile::WriteOwner);
      if (sqlite3_open_v2(copy.toUtf8().constData(), &db_, SQLITE_OPEN_READWRITE,
                          nullptr) != SQLITE_OK ||
          sqlite3_exec(db_, "SELECT count(*) FROM sqlite_master", nullptr,
                       nullptr, nullptr) != SQLITE_OK) {
        sqlite3_close(db_);
        db_ = nullptr;
      }
    }
    in_use |= !db_;
  }
  ~Database() { sqlite3_close(db_); }
  Database(const Database&) = delete;
  Database& operator=(const Database&) = delete;

  // Calls |row| with each line of the answer.
  void read(const char* question,
            const std::function<void(sqlite3_stmt*)>& row) {
    sqlite3_stmt* statement = nullptr;
    if (!db_ || sqlite3_prepare_v2(db_, question, -1, &statement, nullptr) !=
                    SQLITE_OK) {
      return;
    }
    while (sqlite3_step(statement) == SQLITE_ROW) row(statement);
    sqlite3_finalize(statement);
  }

 private:
  // With the profile, which is nobody else's to read.
  QTemporaryDir folder_{ProfileDir() + "/import-XXXXXX"};
  sqlite3* db_ = nullptr;
};

QString Text(sqlite3_stmt* row, int column) {
  return QString::fromUtf8(
      reinterpret_cast<const char*>(sqlite3_column_text(row, column)),
      sqlite3_column_bytes(row, column));
}
QByteArray Bytes(sqlite3_stmt* row, int column) {
  return QByteArray(
      static_cast<const char*>(sqlite3_column_blob(row, column)),
      sqlite3_column_bytes(row, column));
}
// Theirs are microseconds since 1601.
qint64 Milliseconds(qint64 time) {
  return time > 0 ? std::max<qint64>(0, time / 1000 - 11644473600000) : 0;
}

QList<Visit> ReadVisits(const QString& profile, bool& in_use) {
  QList<Visit> visits;
  Database db(profile + "/History", in_use);
  // What the user went to, once for every day: neither frames (3, 4) nor what
  // the address bar made up (10) nor where a redirect only passed through.
  db.read(
      "SELECT u.url, u.title, max(v.visit_time) AS last FROM visits v "
      "JOIN urls u ON u.id = v.url WHERE u.hidden = 0 "
      "AND (v.transition & 255) NOT IN (3, 4, 10) "
      "AND (v.transition & 0x20000000) != 0 "
      "AND (u.url LIKE 'http://%' OR u.url LIKE 'https://%') "
      "GROUP BY u.id, v.visit_time / 86400000000 ORDER BY last DESC "
      "LIMIT 20000",
      [&visits](sqlite3_stmt* row) {
        Visit visit;
        visit.url = Text(row, 0);
        visit.title = Text(row, 1).trimmed();
        if (visit.title.isEmpty()) visit.title = visit.url;
        visit.time = Milliseconds(sqlite3_column_int64(row, 2));
        if (visit.url.size() < 8000) visits.append(visit);
      });
  return visits;
}

void ReadLogins(const QString& profile, const SafeStorage& storage,
                Imported& found) {
  QList<NewLogin> logins;
  QList<QByteArray> sealed;
  // The second one is of who is signed in to the browser itself.
  for (const char* file : {"/Login Data", "/Login Data For Account"}) {
    Database db(profile + file, found.in_use);
    db.read(
        "SELECT signon_realm, origin_url, username_value, password_value, "
        "date_created, date_password_modified FROM logins "
        "WHERE blacklisted_by_user = 0 AND scheme = 0 "
        "AND length(password_value) > 0",
        [&](sqlite3_stmt* row) {
          NewLogin login;
          login.origin = OriginOf(Text(row, 0));
          if (login.origin.isEmpty()) login.origin = OriginOf(Text(row, 1));
          if (login.origin.isEmpty()) return;  // of an app
          login.user = Text(row, 2);
          login.changed = Milliseconds(std::max(sqlite3_column_int64(row, 4),
                                                sqlite3_column_int64(row, 5)));
          logins.append(login);
          sealed.append(Bytes(row, 3));
        });
  }
  const QList<std::optional<QByteArray>> plain = storage.decrypt(sealed);
  for (qsizetype i = 0; i < logins.size(); ++i) {
    if (!plain.at(i)) {
      ++found.locked_logins;
      continue;
    }
    logins[i].password = QString::fromUtf8(*plain.at(i));
    found.logins.append(logins.at(i));
  }
}

void ReadCookies(const QString& profile, const SafeStorage& storage,
                 Imported& found) {
  const QString inside = profile + "/Network/Cookies";
  Database db(QFile::exists(inside) ? inside : profile + "/Cookies",
              found.in_use);
  int version = 0;
  db.read("SELECT value FROM meta WHERE key = 'version'",
          [&version](sqlite3_stmt* row) { version = Text(row, 0).toInt(); });
  QList<ImportedCookie> cookies;
  QList<QByteArray> hosts;
  QList<QByteArray> sealed;
  const int64_t now =
      (QDateTime::currentMSecsSinceEpoch() + 11644473600000) * 1000;
  // Those that hold only inside of one other site keep nobody logged in.
  db.read(
      "SELECT host_key, name, value, encrypted_value, path, creation_utc, "
      "expires_utc, has_expires, is_secure, is_httponly, last_access_utc, "
      "priority, samesite FROM cookies WHERE top_frame_site_key = ''",
      [&](sqlite3_stmt* row) {
        ImportedCookie from;
        CefCookie& cookie = from.cookie;
        const QString host = Text(row, 0);
        const QString path = Text(row, 4);
        cookie.has_expires = sqlite3_column_int(row, 7) != 0;
        cookie.expires.val = sqlite3_column_int64(row, 6);
        if (host.isEmpty() || (cookie.has_expires && cookie.expires.val < now)) {
          return;
        }
        cookie.secure = sqlite3_column_int(row, 8) != 0;
        cookie.httponly = sqlite3_column_int(row, 9) != 0;
        cookie.creation.val = sqlite3_column_int64(row, 5);
        cookie.last_access.val = sqlite3_column_int64(row, 10);
        // Without a domain it stays with the one host, as it was.
        if (host.startsWith('.')) {
          CefString(&cookie.domain) = host.toStdString();
        }
        CefString(&cookie.name) = Text(row, 1).toStdString();
        CefString(&cookie.value) = Text(row, 2).toStdString();
        CefString(&cookie.path) = path.toStdString();
        const int priority = sqlite3_column_int(row, 11);
        cookie.priority = priority <= 0   ? CEF_COOKIE_PRIORITY_LOW
                          : priority == 1 ? CEF_COOKIE_PRIORITY_MEDIUM
                                          : CEF_COOKIE_PRIORITY_HIGH;
        switch (sqlite3_column_int(row, 12)) {
          case 0:
            cookie.same_site = CEF_COOKIE_SAME_SITE_NO_RESTRICTION;
            break;
          case 1:
            cookie.same_site = CEF_COOKIE_SAME_SITE_LAX_MODE;
            break;
          case 2:
            cookie.same_site = CEF_COOKIE_SAME_SITE_STRICT_MODE;
            break;
          default:
            cookie.same_site = CEF_COOKIE_SAME_SITE_UNSPECIFIED;
        }
        from.url = QString("%1://%2%3").arg(
            cookie.secure ? "https" : "http",
            host.startsWith('.') ? host.mid(1) : host, path);
        cookies.append(from);
        hosts.append(host.toUtf8());
        sealed.append(Bytes(row, 3));
      });
  const QList<std::optional<QByteArray>> plain = storage.decrypt(sealed);
  for (qsizetype i = 0; i < cookies.size(); ++i) {
    if (!sealed.at(i).isEmpty()) {
      std::optional<QByteArray> value = plain.at(i);
      // Since version 24 they begin with the hash of whose they are.
      if (value && version >= 24) {
        const QByteArray hash =
            QCryptographicHash::hash(hosts.at(i), QCryptographicHash::Sha256);
        if (value->startsWith(hash)) {
          value->remove(0, hash.size());
        } else {
          value.reset();
        }
      }
      if (!value) {
        ++found.locked_cookies;
        continue;
      }
      CefString(&cookies[i].cookie.value) = value->toStdString();
    }
    found.cookies.append(cookies.at(i));
  }
}

// Counts the answers to setting them.
struct Keeping {
  int left = 0;
  QSet<QString> sites;
  std::function<void(int)> done;
};

class Kept : public CefSetCookieCallback {
 public:
  Kept(std::shared_ptr<Keeping> all, QString site)
      : all_(std::move(all)), site_(std::move(site)) {}
  void OnComplete(bool success) override {
    if (success) all_->sites.insert(site_);
    if (--all_->left > 0) return;
    CefCookieManager::GetGlobalManager(nullptr)->FlushStore(nullptr);
    all_->done(static_cast<int>(all_->sites.size()));
  }

 private:
  const std::shared_ptr<Keeping> all_;
  const QString site_;
  IMPLEMENT_REFCOUNTING(Kept);
};

}  // namespace

void KeepCookies(const QList<ImportedCookie>& cookies,
                 std::function<void(int sites)> done) {
  const auto all = std::make_shared<Keeping>();
  all->done = std::move(done);
  // One more than there are, so that it cannot end before all have been asked.
  all->left = static_cast<int>(cookies.size()) + 1;
  CefRefPtr<CefCookieManager> manager =
      CefCookieManager::GetGlobalManager(nullptr);
  for (const ImportedCookie& from : cookies) {
    CefRefPtr<Kept> kept = new Kept(all, QUrl(from.url).host());
    if (!manager->SetCookie(from.url.toStdString(), from.cookie, kept)) {
      kept->OnComplete(false);
    }
  }
  CefRefPtr<Kept>(new Kept(all, QString()))->OnComplete(false);
}

Imported ReadBrowser(const ImportSource& source, bool visits, bool logins,
                     bool cookies) {
  Imported found;
  // Copies that stayed because the browser was killed while reading.
  QDir home(ProfileDir());
  for (const QString& old : home.entryList({"import-*"}, QDir::Dirs)) {
    QDir(home.filePath(old)).removeRecursively();
  }
  if (visits) found.visits = ReadVisits(source.id, found.in_use);
  if (!logins && !cookies) return found;
  // Opera has its profile right in the folder of the browser.
  const QDir profile(source.id);
  const SafeStorage storage(source.browser,
                            profile.exists("Local State")
                                ? source.id
                                : QFileInfo(source.id).path());
  if (logins) ReadLogins(source.id, storage, found);
  if (cookies) ReadCookies(source.id, storage, found);
  return found;
}

QList<ImportSource> FindImportSources() {
  QList<ImportSource> sources;
  for (const KnownBrowser& browser : KnownBrowsers()) {
    for (const QString& path : browser.dirs) {
      const QDir dir(path);
      if (!dir.exists()) continue;
      const QJsonObject names = ReadObject(dir.filePath("Local State"))["profile"]
                                    .toObject()["info_cache"]
                                    .toObject();
      QStringList profiles =
          dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
      profiles.prepend(".");  // Opera has it right there
      QList<ImportSource> found;
      for (const QString& profile : std::as_const(profiles)) {
        const QString folder = QDir::cleanPath(dir.filePath(profile));
        if (!QFile::exists(folder + "/History") &&
            ReadChromiumBookmarks(folder).isEmpty()) {
          continue;
        }
        // These two are the browser's own, for guests and its first page.
        if (profile == "System Profile" || profile == "Guest Profile") continue;
        QString name = names[profile].toObject()["name"].toString();
        if (name.isEmpty()) name = profile;
        found.append({folder, name, QString::fromUtf8(browser.name)});
      }
      for (ImportSource& source : found) {
        source.name = found.size() > 1
                          ? QStringLiteral("%1 (%2)").arg(
                                QString::fromUtf8(browser.name), source.name)
                          : QString::fromUtf8(browser.name);
        sources.append(source);
      }
    }
  }
  return sources;
}

QList<Favorite> ReadChromiumBookmarks(const QString& profile) {
  QList<Favorite> items;
  int next_id = 1;
  // The second one is of who is signed in to the browser itself.
  for (const char* file : {"/Bookmarks", "/AccountBookmarks"}) {
    const QJsonObject roots = ReadObject(profile + file)["roots"].toObject();
    AddNodes(roots["bookmark_bar"].toObject()["children"].toArray(), 0, next_id,
             items);
    const std::pair<const char*, const char*> kOthers[] = {
        {"other", "기타 즐겨찾기"}, {"synced", "모바일 즐겨찾기"}};
    for (const auto& [key, title] : kOthers) {
      const QJsonArray children =
          roots[QLatin1String(key)].toObject()["children"].toArray();
      if (children.isEmpty()) continue;
      Favorite folder;
      folder.id = next_id++;
      folder.folder = true;
      folder.title = QString::fromUtf8(title);
      items.append(folder);
      AddNodes(children, folder.id, next_id, items);
    }
  }
  return items;
}

QList<Favorite> ReadBookmarksHtml(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly) || file.size() > 64 * 1024 * 1024) {
    return {};
  }
  const QString html = QString::fromUtf8(file.readAll());
  static const QRegularExpression token(
      "<H3([^>]*)>(.*?)</H3>|<A\\s([^>]*)>(.*?)</A>|<(/?)DL[^>]*>",
      QRegularExpression::CaseInsensitiveOption |
          QRegularExpression::DotMatchesEverythingOption);
  static const QRegularExpression tag("<[^>]*>");
  static const QRegularExpression href(
      "\\bHREF=\"([^\"]*)\"", QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression icon(
      "\\bICON=\"(data:image/[^\"]*)\"",
      QRegularExpression::CaseInsensitiveOption);
  QList<Favorite> items;
  QList<int> open;     // the folders around the current line
  int announced = -1;  // the folder whose list comes next
  int next_id = 1;
  for (auto it = token.globalMatch(html); it.hasNext();) {
    const QRegularExpressionMatch m = it.next();
    if (m.capturedStart(1) >= 0) {  // a folder
      // The favorites bar is where everything goes already.
      if (m.captured(1).contains("PERSONAL_TOOLBAR_FOLDER",
                                 Qt::CaseInsensitive)) {
        announced = 0;
        continue;
      }
      Favorite folder;
      folder.id = next_id++;
      folder.parent = open.isEmpty() ? 0 : open.last();
      folder.folder = true;
      folder.title = Unescape(m.captured(2).remove(tag)).trimmed();
      items.append(folder);
      announced = folder.id;
    } else if (m.capturedStart(3) >= 0) {  // a page
      Favorite item;
      item.url = Unescape(href.match(m.captured(3)).captured(1));
      if (!item.url.contains(':') || item.url.startsWith("place:") ||
          item.url.startsWith("javascript:", Qt::CaseInsensitive)) {
        continue;
      }
      item.id = next_id++;
      item.parent = open.isEmpty() ? 0 : open.last();
      item.title = Unescape(m.captured(4).remove(tag)).trimmed();
      if (item.title.isEmpty()) item.title = item.url;
      const QString image = icon.match(m.captured(3)).captured(1);
      if (image.size() < 12000) item.favicon = image;
      items.append(item);
    } else if (m.captured(5).isEmpty()) {
      open.append(announced >= 0 ? announced : open.isEmpty() ? 0 : open.last());
      announced = -1;
    } else if (!open.isEmpty()) {
      open.removeLast();
    }
  }
  return items;
}

QList<NewLogin> ReadPasswordsCsv(const QByteArray& text) {
  // Quotes around what has commas, lines or quotes in it, and those doubled.
  QList<QStringList> lines;
  QStringList line;
  QString value;
  bool quoted = false;
  const QString all = QString::fromUtf8(
      text.startsWith("\xEF\xBB\xBF") ? text.mid(3) : text);
  const auto end = [&]() {
    line.append(value);
    value.clear();
  };
  for (qsizetype i = 0; i < all.size(); ++i) {
    const QChar c = all.at(i);
    if (quoted) {
      if (c != '"') {
        value += c;
      } else if (i + 1 < all.size() && all.at(i + 1) == '"') {
        value += all.at(++i);
      } else {
        quoted = false;
      }
    } else if (c == '"') {
      quoted = true;
    } else if (c == ',') {
      end();
    } else if (c == '\n') {
      end();
      lines.append(std::exchange(line, {}));
    } else if (c != '\r') {
      value += c;
    }
  }
  if (!value.isEmpty() || !line.isEmpty()) {
    end();
    lines.append(line);
  }
  if (lines.isEmpty()) return {};

  const auto column = [&lines](std::initializer_list<const char*> names) {
    for (qsizetype i = 0; i < lines.first().size(); ++i) {
      for (const char* name : names) {
        if (lines.first().at(i).trimmed().compare(QLatin1String(name),
                                                  Qt::CaseInsensitive) == 0) {
          return i;
        }
      }
    }
    return qsizetype(-1);
  };
  const qsizetype url = column({"url", "website", "login_uri", "origin"});
  const qsizetype user = column({"username", "login_username", "user", "email"});
  const qsizetype password = column({"password", "login_password"});
  QList<NewLogin> logins;
  if (url < 0 || password < 0) return logins;
  for (const QStringList& entry : lines.mid(1)) {
    NewLogin login;
    login.origin = OriginOf(entry.value(url).trimmed());
    login.user = user < 0 ? QString() : entry.value(user);
    login.password = entry.value(password);
    if (!login.origin.isEmpty() && !login.password.isEmpty()) {
      logins.append(login);
    }
  }
  return logins;
}
