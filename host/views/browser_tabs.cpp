#include "browser_tabs.h"

#include <QHash>
#include <QJsonArray>
#include <algorithm>

#include "all_tabs.h"
#include "browser_tab.h"
#include "url_util.h"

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

namespace {
int g_next_window_id = 1;
}  // namespace

BrowserTabs::BrowserTabs(bool is_private, QObject* parent)
    : QObject(parent), window_id_(g_next_window_id++), is_private_(is_private) {}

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

bool BrowserTabs::hasPopupsOf(int tabId) const {
  return std::any_of(tabs_.begin(), tabs_.end(), [tabId](BrowserTab* tab) {
    return tab->openerId() == tabId;
  });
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
  connect(tab, &BrowserTab::viewResized, this,
          [this, tab]() { emit tabResized(tab->id()); });
  connect(tab, &BrowserTab::willDiscard, this,
          [this, tab]() { emit tabWillLeave(tab->id()); });
  connect(tab, &BrowserTab::closed, this, [this, tab]() {
    // window.close() reaches this without going through closeTab().
    const int index = tabs_.indexOf(tab);
    if (index >= 0 && !gone_) removeAt(index);
    AllTabs::instance()->addClosed(tab);
  });
  connect(tab, &BrowserTab::focusGained, this,
          [this, tab]() { emit tabFocused(tab->id()); });
  connect(tab, &BrowserTab::escaped, this, &BrowserTabs::asideEscaped);
  connect(tab, &BrowserTab::focusLost, this,
          [this, tab]() { emit tabFocusLost(tab->id()); });
  connect(tab, &BrowserTab::promptsChanged, this,
          [this, tab]() { emit promptsChanged(tab->id()); });
  connect(tab, &BrowserTab::loginField, this,
          [this, tab](const QJsonObject& field) {
            emit loginField(tab->id(), field);
          });
  connect(tab, &BrowserTab::loginMade, this,
          [this, tab]() { emit loginMade(tab->id()); });
  connect(tab, &BrowserTab::linkPointed, this,
          [this, tab](const QString& url) { emit linkPointed(tab->id(), url); });
  connect(tab, &BrowserTab::somethingDragged, this,
          &BrowserTabs::somethingDragged);
  connect(tab, &BrowserTab::textsToTranslate, this,
          [this, tab](const QString& frame, const QString& json) {
            emit textsToTranslate(tab->id(), frame, json);
          });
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

void BrowserTabs::windowGone() {
  gone_ = true;
  // The pages end with the window's views; each reports back when it has.
  for (BrowserTab* tab : std::exchange(tabs_, {})) {
    emit tabClosed(tab->id());
    tab->windowGone();
  }
  activeIndex_ = -1;
  deleteWhenEmpty();
}

void BrowserTabs::deleteWhenEmpty() {
  if (gone_ &&
      findChildren<BrowserTab*>(QString(), Qt::FindDirectChildrenOnly).isEmpty())
    deleteLater();
}

int BrowserTabs::stripCount() const {
  int n = 0;
  while (n < tabs_.size() && !tabs_.at(n)->isAside()) ++n;
  return n;
}

bool BrowserTabs::isAsideGroup(int groupId) const {
  return std::any_of(tabs_.begin() + stripCount(), tabs_.end(),
                     [groupId](BrowserTab* tab) {
                       return tab->groupId() == groupId;
                     });
}

void BrowserTabs::insertAside(BrowserTab* tab, bool select) {
  int index = tabs_.size();
  BrowserTab* opener = tabById(tab->openerId());
  if (opener && opener->isAside()) {
    index = tabs_.indexOf(opener) + 1;
    while (index < tabs_.size() &&
           tabs_.at(index)->openerId() == opener->id()) {
      ++index;
    }
  }
  tabs_.insert(index, tab);
  tab->setActive(false);
  if (select || !asideTab()) selectAside(tab->id());
}

void BrowserTabs::selectAside(int id) {
  BrowserTab* tab = tabById(id);
  if (!tab || !tab->isAside() || id == aside_id_) return;
  aside_id_ = id;
  emit asideChanged();
}

void BrowserTabs::selectAsideRelative(int offset) {
  const int first = stripCount();
  const int n = tabs_.size() - first;
  if (n < 2) return;
  const int at = tabs_.indexOf(asideTab()) - first;
  selectAside(tabs_.at(first + ((at + offset) % n + n) % n)->id());
}

void BrowserTabs::present(int id) {
  BrowserTab* tab = tabById(id);
  if (!tab) return;
  if (!tab->isAside()) {
    setActiveById(id);
    return;
  }
  selectAside(id);
  emit asideRequested();
}

void BrowserTabs::bringBack(int id) {
  BrowserTab* tab = tabById(id);
  if (!tab || !tab->isAside() || tab->isAgent()) return;
  emit tabWillLeave(id);
  removeAt(tabs_.indexOf(tab));
  tab->setAside(false);
  tab->setGroupId(0);
  tab->setOpenerId(0);
  insertTab(tab, true);
  emit tabArrived(id);
  announce(tab);
}

void BrowserTabs::insertTab(BrowserTab* tab, bool activate) {
  if (tab->isAside()) {
    insertAside(tab, activate);
    return;
  }
  const int count = stripCount();
  activate = activate || count == 0;
  if (activate) {
    clearFindState();
    BrowserTab* previous = activeTab();
    if (previous) previous->setActive(false);
    return_to_ = previous ? previous->id() : 0;
  }
  // Tabs opened from a page sit next to it; others go to the end.
  int index = count;
  BrowserTab* opener = tabById(tab->openerId());
  if (opener && !opener->isAside()) {
    index = std::max<int>(tabs_.indexOf(opener) + 1, pinnedCount());
    while (index < count &&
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
  BrowserTab* tab = new BrowserTab(AllTabs::instance()->newTabId(), this);
  tab->setAgent(options.agent);
  tab->setAside(options.agent || options.aside);
  tab->setOpenerId(options.opener_id);
  BrowserTab* opener = tabById(options.opener_id);
  if (groupById(options.group_id)) {
    tab->setGroupId(options.group_id);
  } else if (opener) {
    tab->setGroupId(opener->groupId());
  }
  connectTab(tab);
  insertTab(tab, options.activate);
  tab->createBrowser(url);
  announce(tab);
  emit tabCreated(tab->id());
  return tab;
}

void BrowserTabs::announce(BrowserTab* tab) {
  emit tabsChanged();
  if (!tab->isActive()) return;
  emit activeChanged();
  emit activeMetaChanged();
}

int BrowserTabs::createTab(const QString& url) {
  openTab(url, TabOptions());
  return activeIndex_;
}

BrowserTab* BrowserTabs::preparePopup(BrowserTab* opener, const QString& url) {
  BrowserTab* tab = new BrowserTab(AllTabs::instance()->newTabId(), this);
  tab->setAgent(opener->agentDriven());
  tab->setAside(opener->isAside());
  if (opener->driven()) tab->setDriven();  // the two can reach each other
  tab->setOpenerId(opener->id());
  tab->setGroupId(opener->groupId());
  tab->setInitialUrl(url);
  connectTab(tab);
  return tab;
}

void BrowserTabs::commitPopup(BrowserTab* tab, bool activate) {
  insertTab(tab, activate);
  announce(tab);
  emit tabCreated(tab->id());
  if (tab->browser()) emit tabBrowserReady(tab->id());
}

void BrowserTabs::takeOver(BrowserTabs* from, int id, int index,
                           bool activate) {
  BrowserTab* tab = from ? from->tabById(id) : nullptr;
  if (!tab || from == this || from->is_private_ != is_private_) return;
  if (!tab->isAside() && from->stripCount() == 1 && from->tabs_.size() > 1) {
    from->createTab(kNewTabUrl);  // the agents go on in that window
  }
  const int old_index = from->tabs_.indexOf(tab);
  const bool last = from->tabs_.size() == 1;
  emit from->tabWillLeave(id);
  tab->disconnect(from);
  if (last) {
    from->tabs_.clear();
    from->activeIndex_ = -1;
  } else {
    from->removeAt(old_index);
  }
  tab->setGroupId(0);
  tab->setOpenerId(0);
  tab->setManager(this);
  connectTab(tab);
  insertTab(tab, activate);
  if (index >= 0) moveTabById(id, index);
  emit tabArrived(id);
  announce(tab);
  if (last) emit from->closeRequested();
}

QJsonObject BrowserTabs::sessionJson() const {
  QJsonArray tabs;
  int active_index = 0;
  for (BrowserTab* tab : tabs_) {
    if (tab->isAside() || tab->url().isEmpty()) continue;
    if (tab->isActive()) active_index = tabs.size();
    QJsonObject t;
    t["url"] = tab->url();
    t["title"] = tab->title();
    t["favicon"] = tab->faviconUrl();
    t["groupId"] = tab->groupId();
    if (tab->pinned()) t["pinned"] = true;
    tabs.append(t);
  }
  QJsonArray groups;
  for (const TabGroup& group : groups_) {
    if (isAsideGroup(group.id)) continue;
    QJsonObject g;
    g["id"] = group.id;
    g["title"] = group.title;
    g["color"] = group.color;
    g["collapsed"] = group.collapsed;
    groups.append(g);
  }
  QJsonObject session;
  session["tabs"] = tabs;
  session["groups"] = groups;
  session["active"] = active_index;
  return session;
}

void BrowserTabs::restoreSession(const QJsonObject& session) {
  QHash<int, int> group_ids;  // saved id -> new id
  for (const QJsonValue& v : session.value("groups").toArray()) {
    const QJsonObject g = v.toObject();
    const int id = createGroup(g.value("title").toString(),
                               g.value("color").toString(), QVariantList());
    groupById(id)->collapsed = g.value("collapsed").toBool();
    group_ids.insert(g.value("id").toInt(), id);
  }
  const QJsonArray saved = session.value("tabs").toArray();
  const int active = session.value("active").toInt(0);
  int active_index = 0;
  // Tabs load when they are first brought to the front.
  for (int i = 0; i < saved.size(); ++i) {
    const QJsonObject t = saved.at(i).toObject();
    BrowserTab* tab = new BrowserTab(AllTabs::instance()->newTabId(), this);
    tab->setRestored(t.value("url").toString(), t.value("title").toString(),
                     t.value("favicon").toString());
    tab->setGroupId(group_ids.value(t.value("groupId").toInt(), 0));
    tab->setPinned(t.value("pinned").toBool());
    connectTab(tab);
    if (i == active) active_index = tabs_.size();
    tabs_.append(tab);
    emit tabCreated(tab->id());
  }
  pruneEmptyGroups();
  setActiveIndex(active_index);
}

QList<QJsonObject>& BrowserTabs::closedList() const {
  return is_private_ ? closed_ : AllTabs::instance()->recentlyClosed();
}

QJsonArray BrowserTabs::closedJson() const {
  QJsonArray found;
  const QList<QJsonObject>& closed = closedList();
  for (auto it = closed.crbegin(); it != closed.crend(); ++it) {
    QJsonObject o;
    for (const char* key : {"key", "title", "url", "favicon", "time"}) {
      if (it->contains(key)) o[key] = it->value(key);
    }
    if (const int tabs = it->value("tabs").toArray().size()) o["tabs"] = tabs;
    found.append(o);
  }
  return found;
}

bool BrowserTabs::reopenClosedTab(int key) {
  QList<QJsonObject>& closed = closedList();
  int at = closed.size() - 1;
  while (key && at >= 0 && closed.at(at).value("key").toInt() != key) --at;
  if (at < 0) return false;
  const QJsonObject entry = closed.takeAt(at);
  const QString url = entry.value("url").toString();
  if (url.isEmpty()) {
    emit windowReopened(entry);
    return true;
  }
  const int id = openTab(url, TabOptions())->id();
  // Back to where it was, as far as that is still there.
  if (entry.value("window").toInt() == window_id_) {
    if (groupById(entry.value("groupId").toInt())) {
      setTabGroup(id, entry.value("groupId").toInt());
    }
    if (entry.value("pinned").toBool()) setTabPinned(id, true);
    moveTabById(id, entry.value("index").toInt());
  }
  return true;
}

void BrowserTabs::activateRelative(int offset) {
  // Skip tabs hidden inside collapsed groups.
  const int n = stripCount();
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
  if (!tab->isAside() && stripCount() == 1) {
    if (tabs_.size() == 1) {
      // The tab stays until its window goes, so that a restart brings it back.
      emit closeRequested();
      return;
    }
    // Agents are at work in this window, which closing it would end.
    createTab(kNewTabUrl);
    index = tabs_.indexOf(tab);
  }
  if (!tab->isAside() && !tab->url().isEmpty() &&
      !tab->url().startsWith("thb://chrome/newtab") &&
      tab->url() != "about:blank") {
    AllTabs::addTo(closedList(), QJsonObject{{"url", tab->url()},
                                             {"title", tab->title()},
                                             {"favicon", tab->faviconUrl()},
                                             {"window", window_id_},
                                             {"index", index},
                                             {"groupId", tab->groupId()},
                                             {"pinned", tab->pinned()}});
  }
  emit tabWillLeave(tabId);
  removeAt(index);
  emit tabClosed(tabId);
  tab->closeForGood();
}

void BrowserTabs::closeOtherTabs(int id, bool only_behind) {
  BrowserTab* kept = tabById(id);
  if (!kept || kept->isAside()) return;
  if (!kept->isActive()) setActiveById(id);
  // From the end, so that reopening them one by one puts each in its place.
  for (int i = stripCount() - 1; i >= 0; --i) {
    if (tabs_.at(i) == kept) {
      if (only_behind) return;
    } else if (!tabs_.at(i)->pinned()) {
      closeTab(i);
    }
  }
}

void BrowserTabs::removeAt(int index) {
  if (index == activeIndex_) clearFindState();
  const bool wasActive = (index == activeIndex_);
  const bool wasAside = tabs_.at(index)->id() == aside_id_;
  const int opener = tabs_.at(index)->openerId();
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
  if (wasAside) {
    // The page that opened it, the next one in the panel, or the one before.
    int next = std::min<int>(index, tabs_.size() - 1);
    for (int i = stripCount(); i < tabs_.size(); ++i) {
      if (tabs_.at(i)->id() == opener) next = i;
    }
    aside_id_ = next >= stripCount() ? tabs_.at(next)->id() : 0;
    emit asideChanged();
  }

  pruneEmptyGroups();
  emit tabsChanged();
  emit activeChanged();
  emit activeMetaChanged();
}

int BrowserTabs::indexAfterClosing(int index) {
  // A tab closed right after it was opened leads back to where it came from.
  for (int i = 0; i < tabs_.size(); ++i) {
    if (tabs_.at(i)->id() == return_to_) return i;
  }
  // Otherwise the next one, or the one before, but not one hidden in a
  // collapsed group while there is another.
  const int count = stripCount();
  const auto suits = [this](int i) {
    const TabGroup* group = groupById(tabs_.at(i)->groupId());
    return !(group && group->collapsed);
  };
  for (int i = index; i < count; ++i) {
    if (suits(i)) return i;
  }
  for (int i = index - 1; i >= 0; --i) {
    if (suits(i)) return i;
  }
  return qMin(index, count - 1);
}

void BrowserTabs::setActiveIndex(int index) {
  if (index < 0 || index >= stripCount() || index == activeIndex_) {
    return;
  }
  clearFindState();
  if (activeIndex_ >= 0 && activeIndex_ < tabs_.size()) {
    tabs_.at(activeIndex_)->setActive(false);
  }
  activeIndex_ = index;
  return_to_ = 0;
  tabs_.at(activeIndex_)->setActive(true);
  // The tab on the screen is one that can be seen in the strip.
  TabGroup* group = groupById(tabs_.at(activeIndex_)->groupId());
  if (group && group->collapsed) {
    group->collapsed = false;
    emit groupsChanged();
  }
  emit tabsChanged();
  emit activeChanged();
  emit activeMetaChanged();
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
  if (from < 0 || tabs_.at(from)->isAside()) return;
  // Pinned tabs and the others each keep to their own part.
  const int pinned = pinnedCount();
  index = tabs_.at(from)->pinned()
              ? std::clamp(index, 0, std::max(0, pinned - 1))
              : std::clamp<int>(index, pinned, stripCount() - 1);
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

int BrowserTabs::pinnedCount() const {
  return static_cast<int>(
      std::count_if(tabs_.begin(), tabs_.end(),
                    [](BrowserTab* tab) { return tab->pinned(); }));
}

void BrowserTabs::setTabPinned(int id, bool pinned) {
  BrowserTab* tab = tabById(id);
  if (!tab || tab->isAside() || tab->pinned() == pinned) return;
  BrowserTab* active = activeTab();
  tab->setPinned(pinned);
  if (pinned) tab->setGroupId(0);
  tabs_.removeOne(tab);
  // To the border between the two parts, on its new side.
  tabs_.insert(pinnedCount(), tab);
  activeIndex_ = tabs_.indexOf(active);
  pruneEmptyGroups();
  emit tabsChanged();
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

void BrowserTabs::clearFindState() {
  BrowserTab* tab = activeTab();
  if (tab && tab->browser()) tab->browser()->GetHost()->StopFinding(true);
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
  clearFindState();
}

int BrowserTabs::createGroup(const QString& title, const QString& color,
                             const QVariantList& tabIds) {
  TabGroup group;
  group.id = AllTabs::instance()->newGroupId();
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
    if (!tab) continue;
    if (tab->pinned()) setTabPinned(tab->id(), false);
    tab->setGroupId(group.id);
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
      for (int i = 0; i < stripCount(); ++i) {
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
  if (groupId != 0 && tab->pinned()) setTabPinned(tabId, false);
  tab->setGroupId(groupId);
  pruneEmptyGroups();
  emit tabsChanged();
  emit groupsChanged();
}
