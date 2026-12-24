#include "browser_tabs.h"

#include <QCoreApplication>
#include <QVariantMap>

#include "browser_tab.h"

namespace {

const char* kGroupColors[] = {"blue", "red", "yellow", "green",
                              "pink", "purple", "cyan", "orange", "grey"};

bool isKnownGroupColor(const QString& color) {
  if (color.size() == 7 && color.at(0) == '#') {
    bool ok = true;
    color.mid(1).toUInt(&ok, 16);
    return ok;
  }
  for (const char* name : kGroupColors) {
    if (color == QLatin1String(name)) return true;
  }
  return false;
}

}  // namespace

BrowserTabs* BrowserTabs::instance() {
  static BrowserTabs* instance = new BrowserTabs();
  return instance;
}

BrowserTabs::BrowserTabs(QObject* parent) : QObject(parent) {
  const QString env =
      qEnvironmentVariable("CB_TABS_POSITION").trimmed().toLower();
  if (env == "left" || env == "top") {
    tabsPosition_ = env;
  }
}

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

void BrowserTabs::updateDownload(qint64 id, const QString& name,
                                 const QString& path, const QString& state,
                                 qint64 received, qint64 total) {
  for (DownloadEntry& d : downloads_) {
    if (d.id == id) {
      if (!name.isEmpty()) d.name = name;
      if (!path.isEmpty()) d.path = path;
      if (!state.isEmpty()) d.state = state;
      d.received = received;
      d.total = total;
      emit downloadsChanged();
      return;
    }
  }
  DownloadEntry d;
  d.id = id;
  d.name = name;
  d.path = path;
  d.state = state;
  d.received = received;
  d.total = total;
  downloads_.prepend(d);
  emit downloadsChanged();
}

TabGroup* BrowserTabs::groupById(int id) {
  for (TabGroup& group : groups_) {
    if (group.id == id) {
      return &group;
    }
  }
  return nullptr;
}

int BrowserTabs::createTab(const QString& url) {
  clearFindState(true);
  BrowserTab* tab = new BrowserTab(nextId_++, this);

  connect(tab, &BrowserTab::metaChanged, this, [this, tab]() {
    emit tabsChanged();
    if (tab == activeTab()) {
      emit activeMetaChanged();
    }
    emit tabMetaChanged(tab->id());
  });
  connect(tab, &BrowserTab::browserReady, this,
          [this, tab]() { emit tabBrowserReady(tab->id()); });
  connect(tab, &BrowserTab::willDiscard, this,
          [this, tab]() { emit tabWillDiscard(tab->id()); });
  connect(tab, &BrowserTab::closed, this, [this, tab]() {
    tabs_.removeAll(tab);
    tab->deleteLater();
  });
  connect(tab, &BrowserTab::focusGained, this,
          [this, tab]() { emit tabFocused(tab->id()); });
  connect(tab, &BrowserTab::findResult, this,
          [this, tab](int count, int ordinal, bool) {
            if (tab == activeTab()) {
              find_count_ = count;
              find_ordinal_ = ordinal;
            }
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
  if (tab == activeTab()) clearFindState(true);
  emit tabWillClose(tabId);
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
  pruneEmptyGroups();

  if (tabs_.isEmpty()) {
    QCoreApplication::quit();
  }
}

void BrowserTabs::setActiveIndex(int index) {
  if (index < 0 || index >= tabs_.size() || index == activeIndex_) {
    return;
  }
  clearFindState(true);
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

void BrowserTabs::stop() {
  BrowserTab* tab = activeTab();
  if (tab && tab->browser()) {
    tab->browser()->StopLoad();
  }
}

bool BrowserTabs::canGoBack() const {
  BrowserTab* tab = activeTab();
  return tab && tab->browser() && tab->browser()->CanGoBack();
}

bool BrowserTabs::canGoForward() const {
  BrowserTab* tab = activeTab();
  return tab && tab->browser() && tab->browser()->CanGoForward();
}

void BrowserTabs::moveTabById(int id, int index) {
  int from = -1;
  for (int i = 0; i < tabs_.size(); ++i) {
    if (tabs_.at(i)->id() == id) {
      from = i;
      break;
    }
  }
  if (from < 0) return;
  index = qBound(0, index, tabs_.size() - 1);
  if (from == index) return;
  BrowserTab* active = activeTab();
  BrowserTab* tab = tabs_.takeAt(from);
  tabs_.insert(index, tab);
  activeIndex_ = tabs_.indexOf(active);
  emit tabsChanged();
}

double BrowserTabs::activeZoomLevel() const {
  BrowserTab* tab = activeTab();
  if (!tab || !tab->browser()) return 0.0;
  return tab->browser()->GetHost()->GetZoomLevel();
}

void BrowserTabs::setActiveZoomLevel(double level) {
  BrowserTab* tab = activeTab();
  if (!tab || !tab->browser()) return;
  tab->browser()->GetHost()->SetZoomLevel(level);
}

void BrowserTabs::pruneEmptyGroups() {
  bool changed = false;
  for (int i = groups_.size() - 1; i >= 0; --i) {
    const int gid = groups_.at(i).id;
    bool hasTab = false;
    for (BrowserTab* tab : tabs_) {
      if (tab->groupId() == gid) {
        hasTab = true;
        break;
      }
    }
    if (!hasTab) {
      groups_.removeAt(i);
      changed = true;
    }
  }
  if (changed) {
    emit groupsChanged();
  }
}

void BrowserTabs::clearFindState(bool stop_on_active) {
  if (stop_on_active) {
    if (BrowserTab* tab = activeTab()) {
      if (tab->browser()) tab->browser()->GetHost()->StopFinding(true);
    }
  }
  find_text_.clear();
  find_count_ = 0;
  find_ordinal_ = 0;
}

void BrowserTabs::startFind(const QString& text, bool forward,
                            bool matchCase) {
  BrowserTab* tab = activeTab();
  if (!tab || !tab->browser()) return;
  if (text.isEmpty()) {
    stopFind();
    return;
  }
  find_text_ = text;
  find_case_ = matchCase;
  find_count_ = 0;
  find_ordinal_ = 0;
  tab->browser()->GetHost()->Find(text.toStdString(), forward, matchCase,
                                  false);
}

void BrowserTabs::findNext(bool forward) {
  if (find_text_.isEmpty()) return;
  BrowserTab* tab = activeTab();
  if (!tab || !tab->browser()) return;
  tab->browser()->GetHost()->Find(find_text_.toStdString(), forward, find_case_,
                                  true);
}

void BrowserTabs::stopFind() {
  BrowserTab* tab = activeTab();
  if (tab && tab->browser()) {
    tab->browser()->GetHost()->StopFinding(true);
  }
  find_text_.clear();
  find_count_ = 0;
  find_ordinal_ = 0;
}

int BrowserTabs::createGroup(const QString& title, const QString& color,
                             const QVariantList& tabIds) {
  TabGroup group;
  group.id = nextGroupId_++;
  group.title = title.trimmed();
  if (group.title.isEmpty()) {
    group.title = QStringLiteral("그룹 %1").arg(group.id);
  }
  QString chosen = color.trimmed().toLower();
  if (!isKnownGroupColor(chosen)) {
    chosen = QString::fromLatin1(
        kGroupColors[(groups_.size()) % (sizeof(kGroupColors) / sizeof(kGroupColors[0]))]);
  }
  group.color = chosen;
  groups_.append(group);

  for (const QVariant& value : tabIds) {
    BrowserTab* tab = tabById(value.toInt());
    if (tab) {
      tab->setGroupId(group.id);
    }
  }
  emit groupsChanged();
  emit tabsChanged();
  return group.id;
}

void BrowserTabs::setGroupTitle(int groupId, const QString& title) {
  TabGroup* group = groupById(groupId);
  if (!group) return;
  const QString next = title.trimmed();
  if (next.isEmpty() || group->title == next) return;
  group->title = next;
  emit groupsChanged();
  emit tabsChanged();
}

void BrowserTabs::setGroupColor(int groupId, const QString& color) {
  TabGroup* group = groupById(groupId);
  if (!group) return;
  const QString next = color.trimmed().toLower();
  if (!isKnownGroupColor(next) || group->color == next) return;
  group->color = next;
  emit groupsChanged();
  emit tabsChanged();
}

void BrowserTabs::setGroupCollapsed(int groupId, bool collapsed) {
  TabGroup* group = groupById(groupId);
  if (!group || group->collapsed == collapsed) return;
  group->collapsed = collapsed;
  if (collapsed) {
    // If the active tab just disappeared into the collapsed group, move to
    // the first tab that is still visible.
    BrowserTab* active = activeTab();
    if (active && active->groupId() == groupId) {
      for (int i = 0; i < tabs_.size(); ++i) {
        BrowserTab* candidate = tabs_.at(i);
        const int gid = candidate->groupId();
        if (gid == 0) {
          setActiveIndex(i);
          break;
        }
        TabGroup* candidateGroup = groupById(gid);
        if (candidateGroup && !candidateGroup->collapsed) {
          setActiveIndex(i);
          break;
        }
      }
    }
  }
  emit groupsChanged();
  emit tabsChanged();
}

void BrowserTabs::closeGroup(int groupId) {
  if (!groupById(groupId)) return;
  QList<int> ids;
  for (BrowserTab* tab : tabs_) {
    if (tab->groupId() == groupId) ids.append(tab->id());
  }
  groups_.removeIf([groupId](const TabGroup& g) { return g.id == groupId; });
  emit groupsChanged();
  emit tabsChanged();
  for (int id : ids) {
    closeTabById(id);
  }
}

void BrowserTabs::ungroupGroup(int groupId) {
  if (!groupById(groupId)) return;
  for (BrowserTab* tab : tabs_) {
    if (tab->groupId() == groupId) tab->setGroupId(0);
  }
  groups_.removeIf([groupId](const TabGroup& g) { return g.id == groupId; });
  emit groupsChanged();
  emit tabsChanged();
}

void BrowserTabs::setTabGroup(int tabId, int groupId) {
  BrowserTab* tab = tabById(tabId);
  if (!tab) return;
  if (groupId != 0 && !groupById(groupId)) return;
  if (tab->groupId() == groupId) return;
  tab->setGroupId(groupId);
  pruneEmptyGroups();
  emit tabsChanged();
  emit groupsChanged();
}

bool BrowserTabs::setTabsPosition(const QString& position) {
  const QString next = position.trimmed().toLower();
  if (next != "top" && next != "left") return false;
  if (tabsPosition_ == next) return true;
  tabsPosition_ = next;
  emit tabsPositionChanged();
  return true;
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
