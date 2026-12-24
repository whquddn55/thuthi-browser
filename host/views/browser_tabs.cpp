#include "browser_tabs.h"

#include <QCoreApplication>
#include <QVariantMap>

#include "app.h"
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
    tabs_position_forced_ = true;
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
  emit downloadStarted();
}

void BrowserTabs::setDownloadCallback(
    qint64 id, CefRefPtr<CefDownloadItemCallback> callback) {
  if (callback) {
    download_callbacks_.insert(id, callback);
  } else {
    download_callbacks_.remove(id);
  }
}

bool BrowserTabs::hasRunningDownloads() const {
  return std::any_of(
      downloads_.begin(), downloads_.end(),
      [](const DownloadEntry& d) { return d.state == "in_progress"; });
}

bool BrowserTabs::hasPopupsOf(int tabId) const {
  return std::any_of(tabs_.begin(), tabs_.end(), [tabId](BrowserTab* tab) {
    return tab->openerId() == tabId;
  });
}

void BrowserTabs::setDiscardDelay(int ms) {
  discard_delay_ = std::max(0, ms);
  for (BrowserTab* tab : std::as_const(tabs_)) tab->startDiscardTimer();
}

void BrowserTabs::cancelDownload(qint64 id) {
  if (auto callback = download_callbacks_.take(id)) callback->Cancel();
}

void BrowserTabs::clearFinishedDownloads() {
  downloads_.removeIf(
      [](const DownloadEntry& d) { return d.state != "in_progress"; });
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

void BrowserTabs::connectTab(BrowserTab* tab) {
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
    // window.close() reaches this without going through closeTab().
    const int index = tabs_.indexOf(tab);
    if (index >= 0) closeTab(index);
    closed_tabs_.insert(tab);
    QMetaObject::invokeMethod(
        this, [this, tab]() { reapTab(tab); }, Qt::QueuedConnection);
  });
  connect(tab, &BrowserTab::focusGained, this,
          [this, tab]() { emit tabFocused(tab->id()); });
  connect(tab, &BrowserTab::focusLost, this,
          [this, tab]() { emit tabFocusLost(tab->id()); });
  connect(tab, &BrowserTab::promptsChanged, this,
          [this, tab]() { emit promptsChanged(tab->id()); });
  connect(tab, &BrowserTab::fullscreenRequested, this,
          &BrowserTabs::fullscreenRequested);
  connect(tab, &BrowserTab::findResult, this,
          [this, tab](int count, int ordinal, bool final_update) {
            if (tab != activeTab() || find_text_.isEmpty()) return;
            find_count_ = count;
            find_ordinal_ = ordinal;
            find_done_ = final_update;
            emit findChanged();
          });
}

void BrowserTabs::reapTab(BrowserTab* tab) {
  // |tab| may already be gone; only the set says whether it is still ours.
  if (!closed_tabs_.contains(tab) || tab->referenced()) return;
  closed_tabs_.remove(tab);
  tab->deleteLater();
}

void BrowserTabs::insertTab(BrowserTab* tab, bool activate) {
  activate = activate || tabs_.isEmpty();
  if (activate) {
    clearFindState(true);
    BrowserTab* previous = activeTab();
    if (previous) previous->setActive(false);
    return_to_ = previous ? previous->id() : 0;
  }
  // Tabs opened from a page sit next to it; others go to the end.
  int index = tabs_.size();
  if (BrowserTab* opener = tabById(tab->openerId())) {
    index = tabs_.indexOf(opener) + 1;
    while (index < tabs_.size() &&
           tabs_.at(index)->openerId() == opener->id()) {
      ++index;
    }
  }
  BrowserTab* active = activeTab();
  tabs_.insert(index, tab);
  activeIndex_ = tabs_.indexOf(activate ? tab : active);
  tab->setActive(activate);
}

BrowserTab* BrowserTabs::openTab(const QString& url, const TabOptions& options) {
  BrowserTab* tab = new BrowserTab(nextId_++, this);
  tab->setAgent(options.agent);
  tab->setOpenerId(options.opener_id);
  BrowserTab* opener = tabById(options.opener_id);
  if (groupById(options.group_id)) {
    tab->setGroupId(options.group_id);
  } else if (opener) {
    tab->setGroupId(opener->groupId());
  }
  connectTab(tab);
  insertTab(tab, options.activate);
  tab->createBrowser(parentHandle_, viewWidth_, viewHeight_, url);

  emit tabsChanged();
  if (tab->isActive()) {
    emit activeChanged();
    emit activeMetaChanged();
    emit activeFrameUpdated();
  }
  emit tabCreated(tab->id());
  return tab;
}

int BrowserTabs::createTab(const QString& url) {
  openTab(url, TabOptions());
  return activeIndex_;
}

BrowserTab* BrowserTabs::preparePopup(BrowserTab* opener, const QString& url) {
  BrowserTab* tab = new BrowserTab(nextId_++, this);
  tab->setAgent(opener->agentDriven());
  tab->setOpenerId(opener->id());
  tab->setGroupId(opener->groupId());
  tab->setInitialUrl(url);
  connectTab(tab);
  return tab;
}

void BrowserTabs::commitPopup(BrowserTab* tab, bool activate) {
  insertTab(tab, activate);
  emit tabsChanged();
  if (tab->isActive()) {
    emit activeChanged();
    emit activeMetaChanged();
    emit activeFrameUpdated();
  }
  emit tabCreated(tab->id());
  if (tab->browser()) emit tabBrowserReady(tab->id());
}

int BrowserTabs::restoreGroup(const QString& title, const QString& color,
                              bool collapsed) {
  const int id = createGroup(title, color, QVariantList());
  groupById(id)->collapsed = collapsed;
  return id;
}

int BrowserTabs::restoreTab(const QString& url, const QString& title,
                            const QString& favicon, int groupId) {
  BrowserTab* tab = new BrowserTab(nextId_++, this);
  tab->setRestored(url, title, favicon);
  tab->setGroupId(groupById(groupId) ? groupId : 0);
  connectTab(tab);
  tabs_.append(tab);
  emit tabCreated(tab->id());
  return tab->id();
}

void BrowserTabs::finishRestore(int activeId) {
  pruneEmptyGroups();
  if (tabs_.isEmpty()) return;
  const int index = tabs_.indexOf(tabById(activeId));
  setActiveIndex(qMax(0, index));
}

void BrowserTabs::reopenClosedTab() {
  if (closed_urls_.isEmpty()) return;
  createTab(closed_urls_.takeLast());
}

void BrowserTabs::activateRelative(int offset) {
  // Skip tabs hidden inside collapsed groups.
  const int n = tabs_.size();
  for (int step = 1; step <= n; ++step) {
    const int index = ((activeIndex_ + offset * step) % n + n) % n;
    const TabGroup* group = groupById(tabs_.at(index)->groupId());
    if (group && group->collapsed) continue;
    setActiveIndex(index);
    return;
  }
}

void BrowserTabs::reloadTab(int id, bool ignoreCache) {
  BrowserTab* tab = tabById(id);
  if (!tab || !tab->browser()) return;
  if (ignoreCache) {
    tab->browser()->ReloadIgnoreCache();
  } else {
    tab->browser()->Reload();
  }
}

void BrowserTabs::closeTab(int index) {
  if (index < 0 || index >= tabs_.size()) {
    return;
  }
  BrowserTab* tab = tabs_.at(index);
  const int tabId = tab->id();
  if (tab->isAgent() && tabs_.size() == 1) {
    // An agent finishing its last tab must not take the browser down.
    createTab("thb://chrome/newtab.html");
    index = tabs_.indexOf(tab);
  }
  if (!tab->isAgent() && !tab->url().isEmpty() &&
      !tab->url().startsWith("thb://chrome/newtab") &&
      tab->url() != "about:blank") {
    closed_urls_.append(tab->url());
    if (closed_urls_.size() > 25) closed_urls_.removeFirst();
  }
  if (tab == activeTab()) clearFindState(true);
  emit tabWillClose(tabId);
  const bool wasActive = (index == activeIndex_);
  tabs_.removeAt(index);

  if (tabs_.isEmpty()) {
    activeIndex_ = -1;
  } else if (wasActive) {
    activeIndex_ = indexAfterClosing(index);
    return_to_ = 0;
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
    QuitApp();
  }
}

int BrowserTabs::indexAfterClosing(int index) {
  // A tab closed right after it was opened leads back to where it came from.
  for (int i = 0; i < tabs_.size(); ++i) {
    if (tabs_.at(i)->id() == return_to_) return i;
  }
  // Otherwise the next one, or the one before, but not one of an agent's or
  // one hidden in a collapsed group while there is another.
  const auto suits = [this](int i) {
    const TabGroup* group = groupById(tabs_.at(i)->groupId());
    return !tabs_.at(i)->isAgent() && !(group && group->collapsed);
  };
  for (int i = index; i < tabs_.size(); ++i) {
    if (suits(i)) return i;
  }
  for (int i = index - 1; i >= 0; --i) {
    if (suits(i)) return i;
  }
  return qMin(index, static_cast<int>(tabs_.size()) - 1);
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
  return_to_ = 0;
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
  find_done_ = false;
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

void BrowserTabs::setAgentSession(const AgentSession& session) {
  for (AgentSession& known : agents_) {
    if (known.id != session.id) continue;
    known = session;
    updateAgentTabs();
    return;
  }
  agents_.append(session);
  updateAgentTabs();
}

void BrowserTabs::removeAgentSession(const QString& id) {
  if (agents_.removeIf([&id](const AgentSession& s) { return s.id == id; })) {
    updateAgentTabs();
  }
}

void BrowserTabs::updateAgentTabs() {
  QSet<int> with_user;
  for (const AgentSession& session : agents_) {
    if (session.state == "working") continue;
    with_user.unite(QSet<int>(session.tab_ids.begin(), session.tab_ids.end()));
  }
  for (BrowserTab* tab : tabs_) {
    tab->setUserInControl(with_user.contains(tab->id()));
  }
  emit agentsChanged();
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

void BrowserTabs::forceTabsPosition(const QString& position) {
  tabs_position_forced_ = setTabsPosition(position);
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
