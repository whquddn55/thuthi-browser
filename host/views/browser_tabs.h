#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <atomic>

#include "include/cef_base.h"
#include "include/cef_download_handler.h"

class BrowserTab;

struct TabGroup {
  int id = 0;
  QString title;
  QString color;
  bool collapsed = false;
};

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
  QString name;
  QString path;
  QString state;  // in_progress | completed | canceled
  qint64 received = 0;
  qint64 total = 0;
};

struct TabOptions {
  bool activate = true;
  bool agent = false;
  int opener_id = 0;
  int group_id = 0;
};

// Owns the tab list, active tab selection, tab groups, and the view geometry
// shared by every tab's off-screen browser.
class BrowserTabs : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantList tabs READ tabs NOTIFY tabsChanged)
  Q_PROPERTY(int activeIndex READ activeIndex NOTIFY activeChanged)
  Q_PROPERTY(QString activeUrl READ activeUrl NOTIFY activeMetaChanged)
  Q_PROPERTY(QString activeTitle READ activeTitle NOTIFY activeMetaChanged)
  Q_PROPERTY(bool activeLoading READ activeLoading NOTIFY activeMetaChanged)

 public:
  static BrowserTabs* instance();

  explicit BrowserTabs(QObject* parent = nullptr);

  QVariantList tabs() const;
  int activeIndex() const { return activeIndex_; }
  QString activeUrl() const;
  QString activeTitle() const;
  bool activeLoading() const;

  BrowserTab* activeTab() const;
  BrowserTab* tabById(int id) const;
  BrowserTab* tabByTargetId(const QString& targetId) const;
  const QList<BrowserTab*>& tabList() const { return tabs_; }

  const QList<TabGroup>& groupList() const { return groups_; }
  TabGroup* groupById(int id);
  const QList<AgentSession>& agentSessions() const { return agents_; }
  void setAgentSession(const AgentSession& session);
  void removeAgentSession(const QString& id);
  // The user takes the tabs of an agent over, or gives them back. Its driver
  // answers with setAgentSession.
  void requestAgentControl(const QString& id, bool user) {
    emit agentControlRequested(id, user);
  }
  // Whether pages may open tabs without a click.
  bool blockPopups() const { return block_popups_; }
  void setBlockPopups(bool block) { block_popups_ = block; }
  const QList<DownloadEntry>& downloadList() const { return downloads_; }
  void setDownloadCallback(qint64 id,
                           CefRefPtr<CefDownloadItemCallback> callback);
  bool hasRunningDownloads() const;
  bool hasPopupsOf(int tabId) const;
  // Milliseconds after which hidden tabs give their memory back; 0 is never.
  int discardDelay() const { return discard_delay_; }
  void setDiscardDelay(int ms);
  void cancelDownload(qint64 id);
  void clearFinishedDownloads();
  void requestCopy(const QString& text) { emit copyRequested(text); }
  void requestSearch(const QString& text) { emit searchRequested(text); }
  // Set once the window starts closing, so browsers going away are not
  // mistaken for the user closing tabs.
  bool shuttingDown() const { return shutting_down_; }
  void setShuttingDown(bool value) { shutting_down_ = value; }
  void updateDownload(qint64 id, const QString& name, const QString& path,
                      const QString& state, qint64 received, qint64 total);

  // Opens a foreground tab and returns its index.
  Q_INVOKABLE int createTab(const QString& url);
  BrowserTab* openTab(const QString& url, const TabOptions& options);
  // Popups: CEF creates the browser, so the tab is registered in two steps.
  BrowserTab* preparePopup(BrowserTab* opener, const QString& url);
  void commitPopup(BrowserTab* tab, bool activate);
  // Session restore: tabs load when first activated.
  int restoreGroup(const QString& title, const QString& color, bool collapsed);
  int restoreTab(const QString& url, const QString& title,
                 const QString& favicon, int groupId);
  void finishRestore(int activeId);
  void reopenClosedTab();
  void activateRelative(int offset);
  Q_INVOKABLE void closeTab(int index);
  Q_INVOKABLE void closeTabById(int id);
  void reapTab(BrowserTab* tab);
  Q_INVOKABLE void setActiveById(int id);
  Q_INVOKABLE int activeTabId() const;
  Q_INVOKABLE void setActiveIndex(int index);
  Q_INVOKABLE void navigate(const QString& url);
  Q_INVOKABLE void goBack();
  Q_INVOKABLE void goForward();
  Q_INVOKABLE void reload();
  void reloadTab(int id, bool ignoreCache);
  Q_INVOKABLE void stop();
  Q_INVOKABLE bool canGoBack() const;
  Q_INVOKABLE bool canGoForward() const;
  Q_INVOKABLE void moveTabById(int id, int index);
  Q_INVOKABLE double activeZoomLevel() const;
  Q_INVOKABLE void setActiveZoomLevel(double level);
  void notifyShortcut(const QString& name) { emit shortcut(name); }
  QString findText() const { return find_text_; }
  int findCount() const { return find_count_; }
  int findOrdinal() const { return find_ordinal_; }
  bool findDone() const { return find_done_; }
  void startFind(const QString& text, bool forward, bool matchCase);
  void findNext(bool forward);
  void stopFind();
  Q_INVOKABLE void setParentHandle(qulonglong handle);
  Q_INVOKABLE void setViewSize(int width, int height);

  // Tab groups
  Q_INVOKABLE int createGroup(const QString& title, const QString& color,
                              const QVariantList& tabIds);
  Q_INVOKABLE void setGroupTitle(int groupId, const QString& title);
  Q_INVOKABLE void setGroupColor(int groupId, const QString& color);
  Q_INVOKABLE void setGroupCollapsed(int groupId, bool collapsed);
  Q_INVOKABLE void closeGroup(int groupId);
  Q_INVOKABLE void ungroupGroup(int groupId);
  Q_INVOKABLE void setTabGroup(int tabId, int groupId);

  // Tab strip position: "top" (default) or "left"
  QString tabsPosition() const { return tabsPosition_; }
  bool tabsPositionForced() const { return tabs_position_forced_; }
  void forceTabsPosition(const QString& position);
  Q_INVOKABLE bool setTabsPosition(const QString& position);

 signals:
  void tabsChanged();
  void activeChanged();
  void activeFrameUpdated();
  void activeMetaChanged();
  void tabCreated(int id);
  void tabClosed(int id);
  // Emitted right before a tab's browser is closed so the Views window can
  // make a hidden CefBrowserView visible (closing a hidden view tears down the
  // CEF Views window).
  void tabWillClose(int id);
  void tabFocused(int id);
  void tabFocusLost(int id);
  void tabMetaChanged(int id);
  void tabBrowserReady(int id);
  void tabWillDiscard(int id);
  void groupsChanged();
  void agentsChanged();
  void agentControlRequested(const QString& id, bool user);
  void tabsPositionChanged();
  void shortcut(const QString& name);
  void downloadsChanged();
  void downloadStarted();
  void findChanged();
  void copyRequested(const QString& text);
  void searchRequested(const QString& text);
  void promptsChanged(int id);
  void fullscreenRequested(bool fullscreen);

 private:
  void connectTab(BrowserTab* tab);
  void insertTab(BrowserTab* tab, bool activate);
  int indexAfterClosing(int index);
  void pruneEmptyGroups();
  void clearFindState(bool stop_on_active);
  void updateAgentTabs();

  QList<BrowserTab*> tabs_;
  int discard_delay_ = 0;
  int return_to_ = 0;  // tab in front when the active one was opened
  QSet<BrowserTab*> closed_tabs_;  // waiting for their last reference
  QList<TabGroup> groups_;
  QList<AgentSession> agents_;
  std::atomic<bool> block_popups_{false};
  QList<DownloadEntry> downloads_;
  QStringList closed_urls_;
  QHash<qint64, CefRefPtr<CefDownloadItemCallback>> download_callbacks_;
  bool shutting_down_ = false;
  bool tabs_position_forced_ = false;
  int activeIndex_ = -1;
  int nextId_ = 1;
  int nextGroupId_ = 1;
  QString tabsPosition_ = "top";
  QString find_text_;
  bool find_case_ = false;
  int find_count_ = 0;
  int find_ordinal_ = 0;
  bool find_done_ = false;
  CefWindowHandle parentHandle_ = 0;
  int viewWidth_ = 1024;
  int viewHeight_ = 700;
};
