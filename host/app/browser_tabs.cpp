#include "browser_tabs.h"

#include <QCoreApplication>
#include <QVariantMap>

#include "browser_tab.h"

BrowserTabs* BrowserTabs::instance() {
  static BrowserTabs* instance = new BrowserTabs();
  return instance;
}

BrowserTabs::BrowserTabs(QObject* parent) : QObject(parent) {}

QVariantList BrowserTabs::tabs() const {
  QVariantList list;
  list.reserve(tabs_.size());
  for (int i = 0; i < tabs_.size(); ++i) {
    BrowserTab* tab = tabs_.at(i);
    QVariantMap entry;
    entry["id"] = tab->id();
    entry["index"] = i;
    entry["title"] = tab->title().isEmpty() ? tab->url() : tab->title();
    entry["url"] = tab->url();
    entry["active"] = (i == activeIndex_);
    entry["loading"] = tab->loading();
    entry["discarded"] = tab->discarded();
    list.append(entry);
  }
  return list;
}

QString BrowserTabs::activeUrl() const {
  BrowserTab* tab = activeTab();
  return tab ? tab->url() : QString();
}

QString BrowserTabs::activeTitle() const {
  BrowserTab* tab = activeTab();
  return tab ? tab->title() : QString();
}

bool BrowserTabs::activeLoading() const {
  BrowserTab* tab = activeTab();
  return tab ? tab->loading() : false;
}

BrowserTab* BrowserTabs::activeTab() const {
  if (activeIndex_ < 0 || activeIndex_ >= tabs_.size()) {
    return nullptr;
  }
  return tabs_.at(activeIndex_);
}

BrowserTab* BrowserTabs::tabById(int id) const {
  for (BrowserTab* tab : tabs_) {
    if (tab->id() == id) {
      return tab;
    }
  }
  return nullptr;
}

BrowserTab* BrowserTabs::tabByTargetId(const QString& targetId) const {
  for (BrowserTab* tab : tabs_) {
    if (tab->targetId() == targetId) {
      return tab;
    }
  }
  return nullptr;
}

int BrowserTabs::createTab(const QString& url) {
  BrowserTab* tab = new BrowserTab(nextId_++, this);

  connect(tab, &BrowserTab::frameUpdated, this, [this, tab]() {
    if (tab == activeTab()) {
      emit activeFrameUpdated();
    }
  });
  connect(tab, &BrowserTab::metaChanged, this, [this, tab]() {
    emit tabsChanged();
    if (tab == activeTab()) {
      emit activeMetaChanged();
    }
    emit tabMetaChanged(tab->id());
  });
  connect(tab, &BrowserTab::browserReady, this,
          [tab]() { /* forwarded through tabBrowserReady below */ });
  connect(tab, &BrowserTab::browserReady, this,
          [this, tab]() { emit tabBrowserReady(tab->id()); });
  connect(tab, &BrowserTab::closed, this, [this, tab]() {
    tabs_.removeAll(tab);
    tab->deleteLater();
  });

  if (activeIndex_ >= 0 && activeIndex_ < tabs_.size()) {
    tabs_.at(activeIndex_)->setActive(false);
  }

  tabs_.append(tab);
  activeIndex_ = tabs_.size() - 1;
  tab->createBrowser(parentHandle_, viewWidth_, viewHeight_, url);
  tab->setActive(true);

  emit tabsChanged();
  emit activeChanged();
  emit activeMetaChanged();
  emit activeFrameUpdated();
  emit tabCreated(tab->id());
  return activeIndex_;
}

void BrowserTabs::closeTab(int index) {
  if (index < 0 || index >= tabs_.size()) {
    return;
  }
  BrowserTab* tab = tabs_.at(index);
  const int tabId = tab->id();
  const bool wasActive = (index == activeIndex_);
  tabs_.removeAt(index);

  if (tabs_.isEmpty()) {
    activeIndex_ = -1;
  } else if (wasActive) {
    activeIndex_ = qMin(index, tabs_.size() - 1);
    tabs_.at(activeIndex_)->setActive(true);
  } else if (index < activeIndex_) {
    activeIndex_--;
  }

  emit tabsChanged();
  emit activeChanged();
  emit activeMetaChanged();
  emit activeFrameUpdated();
  emit tabClosed(tabId);

  tab->closeForGood();

  if (tabs_.isEmpty()) {
    QCoreApplication::quit();
  }
}

void BrowserTabs::setActiveIndex(int index) {
  if (index < 0 || index >= tabs_.size() || index == activeIndex_) {
    return;
  }
  if (activeIndex_ >= 0 && activeIndex_ < tabs_.size()) {
    tabs_.at(activeIndex_)->setActive(false);
  }
  activeIndex_ = index;
  tabs_.at(activeIndex_)->setActive(true);
  emit tabsChanged();
  emit activeChanged();
  emit activeMetaChanged();
  emit activeFrameUpdated();
}

void BrowserTabs::closeTabById(int id) {
  for (int i = 0; i < tabs_.size(); ++i) {
    if (tabs_.at(i)->id() == id) {
      closeTab(i);
      return;
    }
  }
}

void BrowserTabs::setActiveById(int id) {
  for (int i = 0; i < tabs_.size(); ++i) {
    if (tabs_.at(i)->id() == id) {
      setActiveIndex(i);
      return;
    }
  }
}

int BrowserTabs::activeTabId() const {
  BrowserTab* tab = activeTab();
  return tab ? tab->id() : -1;
}

void BrowserTabs::navigate(const QString& url) {
  if (BrowserTab* tab = activeTab()) {
    tab->loadUrl(url);
  }
}

void BrowserTabs::goBack() {
  BrowserTab* tab = activeTab();
  if (tab && tab->browser() && tab->browser()->CanGoBack()) {
    tab->browser()->GoBack();
  }
}

void BrowserTabs::goForward() {
  BrowserTab* tab = activeTab();
  if (tab && tab->browser() && tab->browser()->CanGoForward()) {
    tab->browser()->GoForward();
  }
}

void BrowserTabs::reload() {
  BrowserTab* tab = activeTab();
  if (tab && tab->browser()) {
    tab->browser()->Reload();
  }
}

void BrowserTabs::setParentHandle(qulonglong handle) {
  parentHandle_ = static_cast<CefWindowHandle>(handle);
}

void BrowserTabs::setViewSize(int width, int height) {
  if (width <= 0 || height <= 0) {
    return;
  }
  if (width == viewWidth_ && height == viewHeight_) {
    return;
  }
  viewWidth_ = width;
  viewHeight_ = height;
  for (BrowserTab* tab : tabs_) {
    tab->resizeView(width, height);
  }
}
