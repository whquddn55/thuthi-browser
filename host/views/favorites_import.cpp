#include "favorites_import.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>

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

}  // namespace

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
        const QString file = QDir::cleanPath(dir.filePath(profile + "/Bookmarks"));
        if (!QFile::exists(file) || ReadChromiumBookmarks(file).isEmpty()) {
          continue;
        }
        QString name = names[profile].toObject()["name"].toString();
        if (name.isEmpty()) name = profile;
        found.append({file, name});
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

QList<Favorite> ReadChromiumBookmarks(const QString& path) {
  const QJsonObject roots = ReadObject(path)["roots"].toObject();
  QList<Favorite> items;
  int next_id = 1;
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
