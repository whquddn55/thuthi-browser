#include "user_data.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <algorithm>
#include <functional>

#include "all_tabs.h"
#include "app.h"
#include "pb_bridge.h"
#include "url_util.h"
#include "updater.h"
#include "vault.h"

namespace {

constexpr int kMaxVisits = 20000;
constexpr int kVersion = 2;  // of the file with the settings

QString StatePath() { return ProfileDir() + "/thuthi-ui.json"; }
QString HistoryPath() { return ProfileDir() + "/thuthi-history.json"; }

QString SitesPath() { return ProfileDir() + "/thuthi-sites.json"; }

QJsonDocument ReadJson(const QString& path) {
  QFile file(path);
  // The first start has no file yet and gets the defaults.
  return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll())
                                        : QJsonDocument();
}

void WriteJson(const QString& path, const QJsonDocument& json) {
  QDir().mkpath(ProfileDir());
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly)) return;
  // It says where the user has been, which is nobody else's business.
  file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
  file.write(json.toJson(QJsonDocument::Compact));
  file.commit();
}

QString DefaultDownloadsDir() { return QDir::homePath() + "/Downloads"; }

}  // namespace

QString DownloadsDir() {
  const QString chosen = UserData::instance()->settings().download_dir;
  if (!chosen.isEmpty() && QDir().mkpath(chosen) &&
      QFileInfo(chosen).isWritable()) {
    return chosen;
  }
  QDir().mkpath(DefaultDownloadsDir());
  return DefaultDownloadsDir();
}

UserData* UserData::instance() {
  static UserData* instance = new UserData();
  return instance;
}

UserData::UserData() {
  save_timer_.setSingleShot(true);
  save_timer_.setInterval(500);
  connect(&save_timer_, &QTimer::timeout, this, &UserData::saveNow);
  history_timer_.setSingleShot(true);
  connect(&history_timer_, &QTimer::timeout, this, &UserData::writeHistory);
}

void UserData::load() {
  const QJsonObject root = ReadJson(StatePath()).object();

  // Before there were folders, favorites had neither ids nor parents.
  for (const QJsonValue& v : root.value("favorites").toArray()) {
    const QJsonObject o = v.toObject();
    Favorite item;
    item.id = o.value("id").toInt();
    item.parent = o.value("parent").toInt();
    item.folder = o.value("folder").toBool();
    item.title = o.value("title").toString();
    item.url = o.value("url").toString();
    item.favicon = o.value("favicon").toString();
    if (item.url.isEmpty() && !item.folder) continue;
    next_favorite_id_ = std::max(next_favorite_id_, item.id + 1);
    favorites_.append(item);
  }
  for (Favorite& item : favorites_) {
    if (item.id == 0) item.id = next_favorite_id_++;
  }
  for (Favorite& item : favorites_) {
    const Favorite* parent = favoriteById(item.parent);
    if (item.parent && (!parent || !parent->folder)) item.parent = 0;
  }

  // History used to be in the same file.
  const QJsonDocument history = ReadJson(HistoryPath());
  const QJsonArray visits = history.isArray() ? history.array()
                                              : root.value("history").toArray();
  for (const QJsonValue& v : visits) {
    const QJsonObject o = v.toObject();
    Visit visit;
    visit.title = o.value("title").toString();
    visit.url = o.value("url").toString();
    visit.time = static_cast<qint64>(o.value("time").toDouble());
    if (!visit.url.isEmpty()) history_.append(visit);
  }
  if (!history.isArray() && !history_.isEmpty()) saveHistory();
  for (const QJsonValue& v : ReadJson(SitesPath()).array()) {
    seen_origins_.insert(v.toString());
  }

  for (const QJsonValue& v : root.value("workspaces").toArray()) {
    const QJsonObject o = v.toObject();
    Workspace workspace;
    workspace.id = o.value("id").toInt();
    workspace.name = o.value("name").toString();
    for (const QJsonValue& url : o.value("urls").toArray()) {
      workspace.urls.append(url.toString());
    }
    if (workspace.id < 1) continue;
    workspaces_.append(workspace);
    next_workspace_id_ = std::max(next_workspace_id_, workspace.id + 1);
  }

  const QJsonObject saved = root.value("settings").toObject();
  const auto text = [&saved](const char* key, QString& into,
                             const QStringList& allowed) {
    const QString value = saved.value(key).toString();
    if (allowed.contains(value)) into = value;
  };
  const auto flag = [&saved](const char* key, bool& into) {
    into = saved.value(key).toBool(into);
  };
  text("searchEngine", settings_.search_engine, {"google", "naver", "bing"});
  // Bing came first until 0.6.1, and was saved whether or not anyone chose it.
  if (root.value("version").toInt() < kVersion &&
      settings_.search_engine == "bing") {
    settings_.search_engine = "google";
  }
  text("theme", settings_.theme, {"system", "light", "dark"});
  flag("searchSuggestions", settings_.search_suggestions);
  flag("newTabBlank", settings_.new_tab_blank);
  flag("restoreTabs", settings_.restore_tabs);
  flag("parallelBrowser", settings_.parallel_browser);
  flag("sleepTabs", settings_.sleep_tabs);
  flag("blockPopups", settings_.block_popups);
  flag("favoritesBar", settings_.favorites_bar);
  flag("askDownload", settings_.ask_download);
  flag("savePasswords", settings_.save_passwords);
  flag("linkPhone", settings_.link_phone);
  flag("autoUpdate", settings_.auto_update);
  settings_.lock_vault = saved.value("lockVault").toInt(settings_.lock_vault);
  settings_.download_dir = saved.value("downloadDir").toString();
  settings_.translate_to = saved.value("translateTo").toString("ko");

  if (root.contains("shortcuts")) {
    for (const QJsonValue& v : root.value("shortcuts").toArray()) {
      const QJsonObject o = v.toObject();
      shortcuts_.append({o.value("title").toString(),
                         o.value("url").toString(),
                         o.value("favicon").toString()});
    }
  } else {
    shortcuts_ = {
        {"YouTube", "https://www.youtube.com/", QString()},
        {"NAVER", "https://www.naver.com/", QString()},
        {"GitHub", "https://github.com/", QString()},
        {QStringLiteral("위키백과"), "https://ko.wikipedia.org/", QString()},
        {"Gmail", "https://mail.google.com/", QString()},
        {"Google", "https://www.google.com/", QString()},
    };
  }

  // With a single window its tabs were in the session itself.
  const QJsonObject session = root.value("session").toObject();
  if (session.contains("windows")) {
    saved_windows_ = session.value("windows").toArray();
  } else if (!session.value("tabs").toArray().isEmpty()) {
    saved_windows_.append(session);
  }
  saved_geometry_ = root.value("window").toObject();
  // An explicit --tabs= or CB_TABS_POSITION wins over the saved position.
  if (!AllTabs::instance()->tabsPositionForced()) {
    AllTabs::instance()->setTabsPosition(
        root.value("tabsPosition").toString("top"));
  }
}

void UserData::applySettings() {
  bool set = false;
  const int ms = qEnvironmentVariableIntValue("CB_TAB_DISCARD_MS", &set);
  AllTabs::instance()->setDiscardDelay(set                    ? ms
                                       : settings_.sleep_tabs ? 10 * 60 * 1000
                                                              : 0);
  AllTabs::instance()->setBlockPopups(settings_.block_popups);
  AllTabs::instance()->setTheme(settings_.theme);
  Vault::instance()->setLockAfter(settings_.lock_vault);
  Updater::instance()->setAutomatic(settings_.auto_update);
}

QJsonObject UserData::settingsJson() const {
  QJsonObject o;
  o["searchEngine"] = settings_.search_engine;
  o["searchSuggestions"] = settings_.search_suggestions;
  o["newTabBlank"] = settings_.new_tab_blank;
  o["restoreTabs"] = settings_.restore_tabs;
  o["parallelBrowser"] = settings_.parallel_browser;
  o["sleepTabs"] = settings_.sleep_tabs;
  o["blockPopups"] = settings_.block_popups;
  o["favoritesBar"] = settings_.favorites_bar;
  o["theme"] = settings_.theme;
  o["downloadDir"] = settings_.download_dir;
  o["askDownload"] = settings_.ask_download;
  o["savePasswords"] = settings_.save_passwords;
  o["linkPhone"] = settings_.link_phone;
  o["autoUpdate"] = settings_.auto_update;
  o["lockVault"] = settings_.lock_vault;
  o["translateTo"] = settings_.translate_to;
  return o;
}

QString UserData::setSetting(const QString& key, const QString& value) {
  const bool on = value == "1" || value == "true";
  bool* const flag = key == "newTabBlank"       ? &settings_.new_tab_blank
                     : key == "searchSuggestions"
                         ? &settings_.search_suggestions
                     : key == "restoreTabs"     ? &settings_.restore_tabs
                     : key == "parallelBrowser" ? &settings_.parallel_browser
                     : key == "sleepTabs"       ? &settings_.sleep_tabs
                     : key == "blockPopups"     ? &settings_.block_popups
                     : key == "favoritesBar"    ? &settings_.favorites_bar
                     : key == "askDownload"     ? &settings_.ask_download
                     : key == "savePasswords"   ? &settings_.save_passwords
                     : key == "linkPhone"       ? &settings_.link_phone
                     : key == "autoUpdate"      ? &settings_.auto_update
                                                : nullptr;
  if (flag) {
    *flag = on;
  } else if (key == "searchEngine") {
    if (value != "google" && value != "naver" && value != "bing") {
      return "invalid search engine";
    }
    settings_.search_engine = value;
  } else if (key == "theme") {
    if (value != "system" && value != "light" && value != "dark") {
      return "invalid theme";
    }
    settings_.theme = value;
  } else if (key == "lockVault") {
    settings_.lock_vault = std::clamp(value.toInt(), 0, 24 * 60);
  } else if (key == "translateTo") {
    settings_.translate_to = value;
  } else if (key == "downloadDir") {
    if (!value.isEmpty() && !QFileInfo(value).isWritable()) {
      return QStringLiteral("이 폴더에는 저장할 수 없습니다");
    }
    settings_.download_dir =
        value == DefaultDownloadsDir() ? QString() : value;
  } else {
    return "unknown setting";
  }
  if (key == "parallelBrowser") {
    PbBridge::instance()->setEnabled(settings_.parallel_browser);
  }
  applySettings();
  save();
  emit settingsChanged();
  emit changed();
  return QString();
}

// ---------------------------------------------------------------- favorites

QJsonArray UserData::favoritesJson() const {
  QJsonArray array;
  for (const Favorite& item : favorites_) {
    QJsonObject o;
    o["id"] = item.id;
    if (item.parent) o["parent"] = item.parent;
    if (item.folder) o["folder"] = true;
    o["title"] = item.title;
    if (!item.url.isEmpty()) o["url"] = item.url;
    if (!item.favicon.isEmpty()) o["favicon"] = item.favicon;
    array.append(o);
  }
  return array;
}

const Favorite* UserData::favoriteById(int id) const {
  for (const Favorite& item : favorites_) {
    if (item.id == id) return &item;
  }
  return nullptr;
}

const Favorite* UserData::favoriteByUrl(const QString& url) const {
  if (url.isEmpty()) return nullptr;
  for (const Favorite& item : favorites_) {
    if (item.url == url) return &item;
  }
  return nullptr;
}

bool UserData::canBeFavorite(const QString& url) {
  return !url.isEmpty() && url != "about:blank" &&
         !url.startsWith("thb://chrome/newtab");
}

void UserData::favoritesChanged() {
  ++favorites_revision_;
  save();
  emit changed();
}

int UserData::addFavorite(const QString& url, const QString& title,
                          const QString& favicon, int parent) {
  const Favorite* folder = favoriteById(parent);
  Favorite item;
  item.id = next_favorite_id_++;
  item.parent = folder && folder->folder ? parent : 0;
  item.url = url;
  item.title = title.trimmed().isEmpty() ? url : title.trimmed();
  item.favicon = favicon;
  favorites_.append(item);
  favoritesChanged();
  return item.id;
}

int UserData::addFolder(const QString& title, int parent) {
  const int id = addFavorite(QString(), title.trimmed().isEmpty()
                                            ? QStringLiteral("새 폴더")
                                            : title,
                             QString(), parent);
  favorites_.last().folder = true;
  return id;
}

void UserData::updateFavorite(int id, const QString& title,
                              const QString& url) {
  for (Favorite& item : favorites_) {
    if (item.id != id) continue;
    if (!title.trimmed().isEmpty()) item.title = title.trimmed();
    if (!item.folder && !url.trimmed().isEmpty() && url != item.url) {
      item.url = NormalizeUrl(url);
      item.favicon.clear();
    }
    favoritesChanged();
    return;
  }
}

QList<int> UserData::withDescendants(int id) const {
  QList<int> ids{id};
  for (int i = 0; i < ids.size(); ++i) {
    for (const Favorite& item : favorites_) {
      if (item.parent == ids.at(i)) ids.append(item.id);
    }
  }
  return ids;
}

bool UserData::moveFavorite(int id, int parent, int before) {
  const Favorite* item = favoriteById(id);
  const Favorite* folder = favoriteById(parent);
  if (!item || id == before || (parent && (!folder || !folder->folder)) ||
      withDescendants(id).contains(parent)) {
    return false;
  }
  Favorite moved = *item;
  moved.parent = parent;
  favorites_.removeIf([id](const Favorite& f) { return f.id == id; });
  int index = favorites_.size();
  for (int i = 0; i < favorites_.size(); ++i) {
    if (favorites_.at(i).id == before) index = i;
  }
  favorites_.insert(index, moved);
  favoritesChanged();
  return true;
}

void UserData::removeFavorite(int id) {
  const QList<int> ids = withDescendants(id);
  if (favorites_.removeIf(
          [&ids](const Favorite& f) { return ids.contains(f.id); })) {
    favoritesChanged();
  }
}

int UserData::importFavorites(const QList<Favorite>& items, int parent) {
  // Importing twice, or from two browsers, must not double anything: folders
  // are matched by name and place, pages by address and place.
  QHash<int, int> ids;  // theirs -> ours
  int added = 0;
  for (const Favorite& theirs : items) {
    const int into = ids.value(theirs.parent, parent);
    int id = 0;
    for (const Favorite& ours : std::as_const(favorites_)) {
      if (ours.parent == into && ours.folder == theirs.folder &&
          (ours.folder ? ours.title == theirs.title : ours.url == theirs.url)) {
        id = ours.id;
        break;
      }
    }
    if (!id) {
      Favorite item = theirs;
      item.id = id = next_favorite_id_++;
      item.parent = into;
      favorites_.append(item);
      if (!item.folder) ++added;
    }
    ids.insert(theirs.id, id);
  }
  favoritesChanged();
  return added;
}

namespace {

bool CanBeShared(const Favorite& item) {
  return item.folder || item.url.startsWith("https://") ||
         item.url.startsWith("http://");
}

SharedFavorite Shared(const Favorite& item, const QString& path) {
  QString title = CleanFavoriteText(item.title);
  if (title.isEmpty()) title = item.folder ? QStringLiteral("폴더") : item.url;
  return {path, item.folder, title,
          item.folder ? QString() : CleanFavoriteText(item.url)};
}

}  // namespace

SharedFavorites UserData::sharedFavorites() const {
  SharedFavorites shared;
  const std::function<void(int, const QString&)> walk =
      [&](int parent, const QString& path) {
        for (const Favorite& item : favorites_) {
          if (item.parent != parent || !CanBeShared(item)) continue;
          shared.append(Shared(item, path));
          if (item.folder) walk(item.id, shared.last().inside());
        }
      };
  walk(0, QString());
  return TidyFavorites(shared);
}

void UserData::adoptFavorites(const SharedFavorites& shared) {
  QHash<QString, Favorite> ours;
  QHash<QString, QString> icons;
  QList<Favorite> only_here;
  const std::function<void(int, const QString&)> walk =
      [&](int parent, const QString& path) {
        for (const Favorite& item : favorites_) {
          if (item.parent != parent) continue;
          if (!CanBeShared(item)) {
            only_here.append(item);
            continue;
          }
          const SharedFavorite as = Shared(item, path);
          if (!ours.contains(as.key())) ours.insert(as.key(), item);
          if (!item.favicon.isEmpty()) icons.insert(as.url, item.favicon);
          if (item.folder) walk(item.id, as.inside());
        }
      };
  walk(0, QString());

  QList<Favorite> next;
  QHash<QString, int> folders;
  for (const SharedFavorite& theirs : shared) {
    Favorite item;
    const auto had = ours.constFind(theirs.key());
    item.id = had != ours.constEnd() ? had->id : next_favorite_id_++;
    item.parent = folders.value(theirs.path);
    item.folder = theirs.folder;
    item.title = theirs.title;
    item.url = theirs.url;
    if (!item.folder) item.favicon = icons.value(theirs.url);
    if (item.folder) folders.insert(theirs.inside(), item.id);
    next.append(item);
  }
  const QList<int> kept = folders.values();
  for (Favorite& item : only_here) {
    if (!kept.contains(item.parent)) item.parent = 0;
    next.append(item);
  }
  favorites_ = next;
  favoritesChanged();
}

// ------------------------------------------------------------------ history

QJsonArray UserData::historyJson(const QString& search, int limit) const {
  const QStringList words =
      search.split(' ', Qt::SkipEmptyParts, Qt::CaseInsensitive);
  QJsonArray array;
  for (const Visit& visit : history_) {
    if (array.size() >= limit) break;
    if (!std::all_of(words.begin(), words.end(), [&visit](const QString& w) {
          return visit.title.contains(w, Qt::CaseInsensitive) ||
                 visit.url.contains(w, Qt::CaseInsensitive);
        })) {
      continue;
    }
    QJsonObject o;
    o["title"] = visit.title;
    o["url"] = visit.url;
    o["time"] = static_cast<double>(visit.time);
    array.append(o);
  }
  return array;
}

void UserData::recordVisit(const QString& url, const QString& title,
                           bool is_new) {
  if (url.isEmpty()) return;
  const QString shown = title.trimmed().isEmpty() ? url : title.trimmed();
  if (!is_new || (!history_.isEmpty() && history_.first().url == url)) {
    // Several pages may load at a time, so it need not be the last one.
    for (Visit& visit : history_) {
      if (visit.url != url) continue;
      if (visit.title == shown) return;
      visit.title = shown;
      saveHistory();
      return;
    }
    return;
  }
  history_.prepend({shown, url, QDateTime::currentMSecsSinceEpoch()});
  while (history_.size() > kMaxVisits) history_.removeLast();
  saveHistory();
}

int UserData::importHistory(const QList<Visit>& visits) {
  QSet<std::pair<QString, qint64>> known;
  for (const Visit& visit : std::as_const(history_)) {
    known.insert({visit.url, visit.time});
  }
  int added = 0;
  for (const Visit& visit : visits) {
    if (visit.url.isEmpty() || known.contains({visit.url, visit.time})) continue;
    known.insert({visit.url, visit.time});
    history_.append(visit);
    ++added;
  }
  if (added == 0) return 0;
  std::stable_sort(history_.begin(), history_.end(),
                   [](const Visit& a, const Visit& b) { return a.time > b.time; });
  while (history_.size() > kMaxVisits) history_.removeLast();
  saveHistory();
  emit changed();
  return added;
}

void UserData::removeVisit(const QString& url, qint64 time) {
  for (int i = 0; i < history_.size(); ++i) {
    if (history_.at(i).url == url &&
        (time == 0 || history_.at(i).time == time)) {
      history_.removeAt(i);
      break;
    }
  }
  saveHistory();
  emit changed();
}

void UserData::forgetAddress(const QString& url) {
  if (!history_.removeIf([&url](const Visit& v) { return v.url == url; })) {
    return;
  }
  saveHistory();
  emit changed();
}

void UserData::clearHistory(qint64 since) {
  history_.removeIf([since](const Visit& v) { return v.time >= since; });
  AllTabs::instance()->forgetRecentlyClosed();
  // At once: someone clearing it wants it gone.
  writeHistory();
  emit changed();
}

void UserData::noteOrigin(const QString& origin) {
  if (origin.isEmpty() || seen_origins_.contains(origin)) return;
  seen_origins_.insert(origin);
  saveHistory();
}

void UserData::forgetSeenOrigins() {
  seen_origins_.clear();
  writeHistory();
}

void UserData::saveHistory() {
  // A long one is a large file, not to be written with every page.
  if (!stopped_ && !history_timer_.isActive()) {
    history_timer_.start(history_.size() > 4000 ? 20000 : 3000);
  }
}

void UserData::writeHistory() {
  history_timer_.stop();
  WriteJson(HistoryPath(), QJsonDocument(historyJson(QString(), kMaxVisits)));
  WriteJson(SitesPath(),
            QJsonDocument(QJsonArray::fromStringList(seen_origins_.values())));
}

// ---------------------------------------------------------------- shortcuts

namespace {
constexpr int kMaxShortcuts = 12;
}

QJsonArray UserData::shortcutsJson() const {
  QJsonArray array;
  for (const StartTile& shortcut : shortcuts_) {
    QJsonObject o;
    o["title"] = shortcut.title;
    o["url"] = shortcut.url;
    if (!shortcut.favicon.isEmpty()) o["favicon"] = shortcut.favicon;
    array.append(o);
  }
  return array;
}

QString UserData::setShortcut(int index, const QString& title,
                              const QString& url) {
  if (index >= shortcuts_.size()) return "no such shortcut";
  if (index < 0 && shortcuts_.size() >= kMaxShortcuts) {
    return QStringLiteral("바로 가기는 %1개까지 둘 수 있습니다")
        .arg(kMaxShortcuts);
  }
  const QUrl address(NormalizeUrl(url));
  if ((address.scheme() != "https" && address.scheme() != "http") ||
      address.host().isEmpty()) {
    return QStringLiteral("주소를 확인하세요");
  }
  StartTile next;
  next.url = address.toString(QUrl::FullyEncoded);
  next.title = title.trimmed().isEmpty() ? address.host() : title.trimmed();
  if (index < 0) {
    shortcuts_.append(next);
    index = shortcuts_.size() - 1;
  } else {
    if (QUrl(shortcuts_.at(index).url).host() == address.host()) {
      next.favicon = shortcuts_.at(index).favicon;
    }
    shortcuts_[index] = next;
  }
  for (const Favorite& item : std::as_const(favorites_)) {
    if (next.favicon.isEmpty() && !item.favicon.isEmpty() &&
        QUrl(item.url).host() == address.host()) {
      shortcuts_[index].favicon = item.favicon;
      break;
    }
  }
  save();
  return QString();
}

void UserData::moveShortcut(int from, int to) {
  if (from < 0 || to < 0 || from >= shortcuts_.size() ||
      to >= shortcuts_.size()) {
    return;
  }
  shortcuts_.move(from, to);
  save();
}

void UserData::removeShortcut(int index) {
  if (index < 0 || index >= shortcuts_.size()) return;
  shortcuts_.removeAt(index);
  save();
}

void UserData::noteFavicon(const QString& url, const QString& favicon) {
  const QString host = QUrl(url).host();
  for (StartTile& shortcut : shortcuts_) {
    if (host.isEmpty() || QUrl(shortcut.url).host() != host ||
        shortcut.favicon == favicon) {
      continue;
    }
    shortcut.favicon = favicon;
    save();
  }
}

// --------------------------------------------------------------- workspaces

QJsonArray UserData::workspacesJson() const {
  QJsonArray array;
  for (const Workspace& workspace : workspaces_) {
    QJsonObject o;
    o["id"] = workspace.id;
    o["name"] = workspace.name;
    o["urls"] = QJsonArray::fromStringList(workspace.urls);
    array.append(o);
  }
  return array;
}

int UserData::addWorkspace(const QString& name, const QStringList& urls) {
  Workspace workspace;
  workspace.id = next_workspace_id_++;
  workspace.name = name.trimmed();
  if (workspace.name.isEmpty()) {
    workspace.name = QStringLiteral("작업 공간 %1").arg(workspace.id);
  }
  workspace.urls = urls;
  workspaces_.append(workspace);
  save();
  emit changed();
  return workspace.id;
}

void UserData::removeWorkspace(int id) {
  workspaces_.removeIf([id](const Workspace& w) { return w.id == id; });
  save();
  emit changed();
}

// ------------------------------------------------------------------- saving

void UserData::save() {
  if (!stopped_) save_timer_.start();
}

void UserData::saveNow() {
  if (stopped_) return;
  save_timer_.stop();
  QJsonObject root;
  root["version"] = kVersion;
  root["favorites"] = favoritesJson();
  root["workspaces"] = workspacesJson();
  root["shortcuts"] = shortcutsJson();
  root["settings"] = settingsJson();
  if (session_windows_) {
    root["session"] = QJsonObject{{"windows", session_windows_()}};
  }
  if (session_geometry_) root["window"] = session_geometry_();
  root["tabsPosition"] = AllTabs::instance()->tabsPosition();
  WriteJson(StatePath(), QJsonDocument(root));
}

void UserData::stopSaving() {
  if (stopped_) return;
  if (history_timer_.isActive()) writeHistory();
  saveNow();
  stopped_ = true;
}
