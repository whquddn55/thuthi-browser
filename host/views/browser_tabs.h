#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QVariantList>

#include "include/cef_base.h"

class BrowserTab;

// Owns the tab list, active tab selection, and the view geometry shared by
// every tab's off-screen browser.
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
  Q_INVOKABLE void setParentHandle(qulonglong handle);
  Q_INVOKABLE void setViewSize(int width, int height);

 signals:
  void tabsChanged();
  void activeChanged();
  void activeFrameUpdated();
  void activeMetaChanged();
  void tabCreated(int id);
  void tabClosed(int id);
  void tabMetaChanged(int id);
  void tabBrowserReady(int id);
  void tabWillDiscard(int id);

 private:
  QList<BrowserTab*> tabs_;
  int activeIndex_ = -1;
  int nextId_ = 1;
  CefWindowHandle parentHandle_ = 0;
  int viewWidth_ = 1024;
  int viewHeight_ = 700;
};
