#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <functional>

#include "favorites_merge.h"

struct Favorite {
  int id = 0;
  int parent = 0;  // the folder it is in; 0 is the favorites bar itself
  bool folder = false;
  QString title;
  QString url;
  QString favicon;  // data: URL
};

struct Visit {
  QString title;
  QString url;
  qint64 time = 0;
};

struct Workspace {
  int id = 0;
  QString name;
  QStringList urls;
};

// A tile of the new tab page.
struct StartTile {
  QString title;
  QString url;
  QString favicon;  // data: URL, once the site was visited
};

struct Settings {
  QString search_engine = "google";
  // Ask it how a search may go on while it is being typed.
  bool search_suggestions = true;
  bool new_tab_blank = false;
  bool restore_tabs = true;
  bool parallel_browser = false;
  bool sleep_tabs = false;
  bool block_popups = false;
  bool favorites_bar = false;
  QString theme = "system";  // system | light | dark
  QString download_dir;      // empty: ~/Downloads
  bool ask_download = false;
  bool save_passwords = true;
  bool link_phone = true;  // without a code, over Tailscale
  bool auto_update = true;
  int lock_vault = 15;  // minutes without use; 0 is not before the end
  QString translate_to = "ko";
};

// Where downloads go, created on demand.
QString DownloadsDir();

// Favorites, history, workspaces and settings: what every window shares and
// what outlives the browser. Kept in thuthi-ui.json and thuthi-history.json.
class UserData : public QObject {
  Q_OBJECT

 public:
  static UserData* instance();

  void load();
  // Hands the settings to the parts of the browser they are about.
  void applySettings();
  const Settings& settings() const { return settings_; }
  QJsonObject settingsJson() const;
  // Empty when fine, else what is wrong.
  QString setSetting(const QString& key, const QString& value);

  const QList<Favorite>& favorites() const { return favorites_; }
  // Goes up with every change, so pages know when to fetch the list again.
  int favoritesRevision() const { return favorites_revision_; }
  QJsonArray favoritesJson() const;
  const Favorite* favoriteById(int id) const;
  const Favorite* favoriteByUrl(const QString& url) const;
  // Whether a page can be a favorite at all.
  static bool canBeFavorite(const QString& url);
  int addFavorite(const QString& url, const QString& title,
                  const QString& favicon, int parent = 0);
  int addFolder(const QString& title, int parent = 0);
  void updateFavorite(int id, const QString& title, const QString& url);
  // Puts it into |parent| in front of |before|, or at the end for 0.
  bool moveFavorite(int id, int parent, int before);
  // A folder goes with everything in it.
  void removeFavorite(int id);
  // Adds |items|, whose ids and parents refer to each other, below |parent|.
  // Returns how many pages were new.
  int importFavorites(const QList<Favorite>& items, int parent);
  // What the phone gets to see of them, and back. Those that only mean something
  // here (pages of ours, files) are left out and stay as they are.
  SharedFavorites sharedFavorites() const;
  void adoptFavorites(const SharedFavorites& shared);

  const QList<Visit>& history() const { return history_; }  // newest first
  QJsonArray historyJson(const QString& search, int limit) const;
  // |is_new| is false when only the title of a page already visited changed.
  void recordVisit(const QString& url, const QString& title, bool is_new);
  // Puts |visits| in between, by their time. Returns how many were not there.
  int importHistory(const QList<Visit>& visits);
  void removeVisit(const QString& url, qint64 time);
  // The origins of all frames ever loaded, for clearing what sites stored.
  // They stay after the history was cleared, but not after that.
  const QSet<QString>& seenOrigins() const { return seen_origins_; }
  void noteOrigin(const QString& origin);
  void forgetSeenOrigins();
  // Everything since |since| (ms), or all of it for 0.
  void clearHistory(qint64 since = 0);

  // The same without asking for the time: every visit to |url|.
  void forgetAddress(const QString& url);

  QJsonArray shortcutsJson() const;
  // Empty when fine, else what is wrong. |index| -1 adds one.
  QString setShortcut(int index, const QString& title, const QString& url);
  void moveShortcut(int from, int to);
  void removeShortcut(int index);
  // The icon of the site at |url|, seen just now.
  void noteFavicon(const QString& url, const QString& favicon);

  const QList<Workspace>& workspaces() const { return workspaces_; }
  QJsonArray workspacesJson() const;
  int addWorkspace(const QString& name, const QStringList& urls);
  void removeWorkspace(int id);

  // The windows of the last run: {tabs, groups, active, x, y, width, height,
  // maximized}.
  QJsonArray savedWindows() const { return saved_windows_; }
  QJsonObject savedGeometry() const { return saved_geometry_; }
  void setSession(std::function<QJsonArray()> windows,
                  std::function<QJsonObject()> geometry) {
    session_windows_ = std::move(windows);
    session_geometry_ = std::move(geometry);
  }

  void save();  // soon
  void saveNow();
  // From here on the windows are going away, which must not be saved.
  void stopSaving();

 signals:
  void changed();
  void settingsChanged();

 private:
  UserData();
  void saveHistory();
  void writeHistory();
  void favoritesChanged();
  QList<int> withDescendants(int id) const;

  Settings settings_;
  QList<Favorite> favorites_;
  int next_favorite_id_ = 1;
  int favorites_revision_ = 1;
  QList<Visit> history_;
  QSet<QString> seen_origins_;
  QList<Workspace> workspaces_;
  int next_workspace_id_ = 1;
  QList<StartTile> shortcuts_;
  QJsonArray saved_windows_;
  QJsonObject saved_geometry_;
  std::function<QJsonArray()> session_windows_;
  std::function<QJsonObject()> session_geometry_;
  QTimer save_timer_;
  QTimer history_timer_;
  bool stopped_ = false;
};
