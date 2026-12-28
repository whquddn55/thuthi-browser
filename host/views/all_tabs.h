#pragma once

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <functional>

#include "include/cef_download_handler.h"
#include "include/cef_request_context.h"
#include "include/cef_request_context_handler.h"

class BrowserTab;
class BrowserTabs;

// An agent at work in some of the tabs, as its driver describes it over CDP
// (ThuthiBrowser.setAgentSession).
struct AgentSession {
  QString id;
  QString name;
  QString color;
  QString status;
  // working | taken (the user took over) | handed (the agent asks the user to
  // take over; status says what for)
  QString state;
  QList<int> tab_ids;
};

struct DownloadEntry {
  qint64 id = 0;
  bool is_private = false;
  QString name;
  QString path;
  QString state;  // in_progress | completed | canceled | failed
  bool paused = false;
  QString url;   // where to get it again
  QString note;  // more about how it went
  qint64 received = 0;
  qint64 total = 0;
};

// The tabs of every window, and what the windows have in common. Lives as long
// as the process, so callbacks that arrive from other threads or after a window
// is gone go through here.
class AllTabs : public QObject {
  Q_OBJECT

 public:
  static AllTabs* instance();

  void add(BrowserTabs* window);
  void remove(BrowserTabs* window);
  // The window the user turned to last.
  void setCurrent(BrowserTabs* window);
  BrowserTabs* current() const;
  // Where tabs opened by scripts go: never into a private window.
  BrowserTabs* forScripts();
  // Opens a window for forScripts() when there is none.
  void setWindowMaker(std::function<void()> maker) {
    window_maker_ = std::move(maker);
  }
  const QList<BrowserTabs*>& windows() const { return windows_; }

  BrowserTab* tabById(int id) const;
  BrowserTabs* windowOfTab(int id) const;
  BrowserTabs* windowOfGroup(int id) const;
  // What scripts get to see: private windows are left out.
  QList<BrowserTab*> scriptTabs() const;
  BrowserTab* scriptTabById(int id) const;
  BrowserTab* tabByTargetId(const QString& targetId) const;
  // Where agents open tabs: all in one window, so that one panel shows them.
  BrowserTabs* forAgents();
  int newTabId() { return next_tab_id_++; }
  int newGroupId() { return next_group_id_++; }
  // Puts a tab into a group, also into one in another window.
  void setTabGroup(int tabId, int groupId);

  // Closed tabs stay around until nothing refers to them any more.
  void addClosed(BrowserTab* tab);
  void reapTab(BrowserTab* tab);

  // Private windows share one profile in memory, gone with the last of them.
  // |ready| runs once pages can be opened in it.
  void withContext(bool is_private, std::function<void()> ready);
  CefRefPtr<CefRequestContext> context(bool is_private) const;
  QList<CefRefPtr<CefRequestContext>> contexts() const;

  // Recently closed tabs ({url, title, favicon, window, index, groupId, pinned})
  // and windows ({tabs, groups, active}), newest last. Each gets a {key} to ask
  // for it by, and the {time} it was closed.
  void addRecentlyClosed(const QJsonObject& entry) {
    addTo(recently_closed_, entry);
  }
  QList<QJsonObject>& recentlyClosed() { return recently_closed_; }
  static void addTo(QList<QJsonObject>& closed, QJsonObject entry);
  void forgetRecentlyClosed() { recently_closed_.clear(); }

  const QList<AgentSession>& agentSessions() const { return agents_; }
  void setAgentSession(const AgentSession& session);
  void removeAgentSession(const QString& id);
  // The user takes the tabs of an agent over, or gives them back. Its driver
  // answers with setAgentSession.
  void requestAgentControl(const QString& id, bool user) {
    emit agentControlRequested(id, user);
  }

  // Whether pages are kept from opening tabs without a click, where nothing
  // else was set for the site.
  void setBlockPopups(bool block);
  // What pages are told the user prefers: "system", "light" or "dark".
  void setTheme(const QString& theme);
  // Milliseconds after which hidden tabs give their memory back; 0 is never.
  int discardDelay() const { return discard_delay_; }
  void setDiscardDelay(int ms);

  // Tab strip position: "top" (default) or "left"
  QString tabsPosition() const { return tabs_position_; }
  bool tabsPositionForced() const { return tabs_position_forced_; }
  void forceTabsPosition(const QString& position);
  bool setTabsPosition(const QString& position);

  const QList<DownloadEntry>& downloads() const { return downloads_; }
  const DownloadEntry* download(qint64 id) const;
  bool hasRunningDownloads() const;
  // CEF counts downloads separately for the private profile.
  static qint64 downloadId(uint32_t cef_id, bool is_private) {
    return static_cast<qint64>(cef_id) + (is_private ? qint64(1) << 32 : 0);
  }
  void updateDownload(const DownloadEntry& entry, BrowserTabs* origin);
  void setDownloadCallback(qint64 id,
                           CefRefPtr<CefDownloadItemCallback> callback);
  void cancelDownload(qint64 id);
  void pauseDownload(qint64 id, bool pause);
  void forgetDownload(qint64 id);
  void clearFinishedDownloads(bool is_private);

 signals:
  void tabCreated(int id);
  void tabClosed(int id);
  void tabMetaChanged(int id);
  void tabBrowserReady(int id);
  void tabResized(int id);
  void windowsChanged();
  void agentsChanged();
  void agentControlRequested(const QString& id, bool user);
  void tabsPositionChanged();
  void downloadsChanged();
  void downloadStarted(BrowserTabs* origin);

 private:
  AllTabs();
  void updateAgentTabs();

  QList<BrowserTabs*> windows_;  // the one used last comes first
  std::function<void()> window_maker_;
  int next_tab_id_ = 1;
  int next_group_id_ = 1;
  QSet<BrowserTab*> closed_tabs_;  // waiting for their last reference
  CefRefPtr<CefRequestContext> private_context_;
  bool private_ready_ = false;
  QList<std::function<void()>> waiting_for_private_;
  QList<QJsonObject> recently_closed_;
  QList<AgentSession> agents_;
  bool block_popups_ = false;
  QString theme_ = "system";
  int discard_delay_ = 0;
  QString tabs_position_ = "top";
  bool tabs_position_forced_ = false;
  QList<DownloadEntry> downloads_;
  QHash<qint64, CefRefPtr<CefDownloadItemCallback>> download_callbacks_;
};
