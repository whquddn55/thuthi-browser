#pragma once

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <functional>

class BrowserTab;

struct TabGroup {
  int id = 0;
  QString title;
  QString color;
  bool collapsed = false;
};

struct TabOptions {
  bool activate = true;
  bool agent = false;
  bool aside = false;  // among the agents' tabs, which |agent| implies
  int opener_id = 0;
  int group_id = 0;
};

// The tabs of one window: their order, which one is in front, groups, and the
// search in the page. AllTabs has what the windows share.
//
// Tabs that are "aside" belong to agents and show in a panel of their own. They
// come after all others in the list and are never the active one.
class BrowserTabs : public QObject {
  Q_OBJECT

 public:
  BrowserTabs(bool is_private, QObject* parent);

  int windowId() const { return window_id_; }
  // Nothing done in a private window is written down.
  bool isPrivate() const { return is_private_; }

  int activeIndex() const { return activeIndex_; }
  bool activeLoading() const;
  BrowserTab* activeTab() const;
  int activeTabId() const;
  BrowserTab* tabById(int id) const;
  const QList<BrowserTab*>& tabList() const { return tabs_; }
  // How many of them are in the tab strip; the rest is aside.
  int stripCount() const;
  // The one the panel shows, or null if there is none.
  BrowserTab* asideTab() const { return tabById(aside_id_); }
  void selectAside(int id);
  // The next or previous one in the panel.
  void selectAsideRelative(int offset);
  // Shows the tab to the user, wherever it is.
  void present(int id);
  // Moves a tab the user opened from an agent's page to the tab strip.
  void bringBack(int id);
  bool isAsideGroup(int groupId) const;

  const QList<TabGroup>& groupList() const { return groups_; }
  TabGroup* groupById(int id);
  bool hasPopupsOf(int tabId) const;
  // Keys that are not for the page, although it has the keyboard.
  void setKeyTaker(std::function<bool(int id, int key)> taker) {
    key_taker_ = std::move(taker);
  }
  bool takesKey(int id, int key) const {
    return key_taker_ && key_taker_(id, key);
  }
  void requestCopy(const QString& text) { emit copyRequested(text); }
  void requestImageCopy(int id, const QString& url) {
    emit imageCopyRequested(id, url);
  }
  void requestSearch(const QString& text) { emit searchRequested(text); }
  void requestWindow(const QString& url, bool is_private) {
    emit windowRequested(url, is_private);
  }

  // Set once the window starts closing, so browsers going away are not
  // mistaken for the user closing tabs.
  bool shuttingDown() const { return shutting_down_; }
  void setShuttingDown(bool value) { shutting_down_ = value; }
  // The window is gone, and its pages with it. This object goes as soon as the
  // last of them has.
  void windowGone();
  void deleteWhenEmpty();

  // Opens a foreground tab and returns its index.
  int createTab(const QString& url);
  BrowserTab* openTab(const QString& url, const TabOptions& options);
  // Popups: CEF creates the browser, so the tab is registered in two steps.
  BrowserTab* preparePopup(BrowserTab* opener, const QString& url);
  void commitPopup(BrowserTab* tab, bool activate);
  // Moves a tab here, page and all. |index| -1 is the end.
  void takeOver(BrowserTabs* from, int id, int index, bool activate);

  // What a restart needs, and back: {tabs, groups, active}.
  QJsonObject sessionJson() const;
  void restoreSession(const QJsonObject& session);
  // The one closed last, or the one with that key. False when there is none.
  bool reopenClosedTab(int key = 0);
  // What there is to reopen from here, the latest first: [{key, title, url,
  // favicon, time, tabs}]; |tabs| is their number in a window.
  QJsonArray closedJson() const;

  void activateRelative(int offset);
  void closeTab(int index);
  void closeTabById(int id);
  // All but that one, or those behind it. Pinned tabs stay.
  void closeOtherTabs(int id, bool only_behind);
  void setActiveById(int id);
  void setActiveIndex(int index);
  void navigate(const QString& url);
  void goBack();
  void goForward();
  void reloadTab(int id, bool ignoreCache);
  void stop();
  bool canGoBack() const;
  bool canGoForward() const;
  void moveTabById(int id, int index);
  // Pinned tabs stay at the front, shown by their icon only.
  void setTabPinned(int id, bool pinned);
  int pinnedCount() const;
  double activeZoomLevel() const;
  void notifyShortcut(const QString& name) { emit shortcut(name); }

  QString findText() const { return find_text_; }
  int findCount() const { return find_count_; }
  int findOrdinal() const { return find_ordinal_; }
  bool findDone() const { return find_done_; }
  void startFind(const QString& text, bool forward, bool matchCase);
  void findNext(bool forward);
  void stopFind();

  int createGroup(const QString& title, const QString& color,
                  const QVariantList& tabIds);
  void setGroupTitle(int groupId, const QString& title);
  void setGroupColor(int groupId, const QString& color);
  void setGroupCollapsed(int groupId, bool collapsed);
  void closeGroup(int groupId);
  void ungroupGroup(int groupId);
  void setTabGroup(int tabId, int groupId);

 signals:
  void tabsChanged();
  void activeChanged();
  void activeMetaChanged();
  void asideChanged();
  // Someone wants the user to see the selected tab of the panel.
  void asideRequested();
  void asideEscaped();
  void tabCreated(int id);
  void tabClosed(int id);
  // Right before a tab's view leaves this window, for good or for another one.
  void tabWillLeave(int id);
  void tabArrived(int id);
  void tabFocused(int id);
  void tabFocusLost(int id);
  void tabMetaChanged(int id);
  void tabBrowserReady(int id);
  void tabResized(int id);
  void groupsChanged();
  void shortcut(const QString& name);
  void findChanged();
  void copyRequested(const QString& text);
  void imageCopyRequested(int id, const QString& url);
  void linkPointed(int id, const QString& url);
  void somethingDragged();
  void searchRequested(const QString& text);
  void windowRequested(const QString& url, bool is_private);
  void windowReopened(const QJsonObject& session);
  // The last tab is to be closed, which takes the window along.
  void closeRequested();
  void promptsChanged(int id);
  void loginField(int id, const QJsonObject& field);
  void loginMade(int id);
  void textsToTranslate(int id, const QString& frame, const QString& json);
  void fullscreenRequested(bool fullscreen);

 private:
  void connectTab(BrowserTab* tab);
  void insertTab(BrowserTab* tab, bool activate);
  void announce(BrowserTab* tab);
  int indexAfterClosing(int index);
  void removeAt(int index);
  void pruneEmptyGroups();
  void clearFindState();
  void insertAside(BrowserTab* tab, bool select);
  QList<QJsonObject>& closedList() const;

  const int window_id_;
  const bool is_private_;
  bool gone_ = false;
  QList<BrowserTab*> tabs_;
  int return_to_ = 0;  // tab in front when the active one was opened
  QList<TabGroup> groups_;
  mutable QList<QJsonObject> closed_;  // a private window keeps its own
  bool shutting_down_ = false;
  int activeIndex_ = -1;
  std::function<bool(int id, int key)> key_taker_;
  int aside_id_ = 0;
  QString find_text_;
  bool find_case_ = false;
  int find_count_ = 0;
  int find_ordinal_ = 0;
  bool find_done_ = false;
};
