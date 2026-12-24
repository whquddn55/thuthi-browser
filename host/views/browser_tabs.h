#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QVariantList>

#include "include/cef_base.h"

class BrowserTab;

struct TabGroup {
  int id = 0;
  QString title;
  QString color;
  bool collapsed = false;
};

struct DownloadEntry {
  qint64 id = 0;
  QString name;
  QString path;
  QString state;  // in_progress | completed | canceled
  qint64 received = 0;
  qint64 total = 0;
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
  const QList<DownloadEntry>& downloadList() const { return downloads_; }
  void updateDownload(qint64 id, const QString& name, const QString& path,
                      const QString& state, qint64 received, qint64 total);

  Q_INVOKABLE int createTab(const QString& url);
  Q_INVOKABLE void closeTab(int index);
  Q_INVOKABLE void closeTabById(int id);
  Q_INVOKABLE void setActiveById(int id);
  Q_INVOKABLE int activeTabId() const;
  Q_INVOKABLE void setActiveIndex(int index);
  Q_INVOKABLE void navigate(const QString& url);
  Q_INVOKABLE void goBack();
  Q_INVOKABLE void goForward();
  Q_INVOKABLE void reload();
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
  void tabMetaChanged(int id);
  void tabBrowserReady(int id);
  void tabWillDiscard(int id);
  void groupsChanged();
  void tabsPositionChanged();
  void shortcut(const QString& name);
  void downloadsChanged();

 private:
  void pruneEmptyGroups();
  void clearFindState(bool stop_on_active);

  QList<BrowserTab*> tabs_;
  QList<TabGroup> groups_;
  QList<DownloadEntry> downloads_;
  int activeIndex_ = -1;
  int nextId_ = 1;
  int nextGroupId_ = 1;
  QString tabsPosition_ = "top";
  QString find_text_;
  bool find_case_ = false;
  int find_count_ = 0;
  int find_ordinal_ = 0;
  CefWindowHandle parentHandle_ = 0;
  int viewWidth_ = 1024;
  int viewHeight_ = 700;
};
