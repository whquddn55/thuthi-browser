#include "all_tabs.h"

#include <QDateTime>
#include <algorithm>
#include <utility>

#include "browser_tab.h"
#include "browser_tabs.h"
#include "chrome_ui.h"

AllTabs* AllTabs::instance() {
  static AllTabs* instance = new AllTabs();
  return instance;
}

AllTabs::AllTabs() {
  const QString env =
      qEnvironmentVariable("CB_TABS_POSITION").trimmed().toLower();
  if (!env.isEmpty()) forceTabsPosition(env);
}

void AllTabs::add(BrowserTabs* window) {
  windows_.prepend(window);
  if (!window->isPrivate()) {
    connect(window, &BrowserTabs::tabCreated, this, &AllTabs::tabCreated);
    connect(window, &BrowserTabs::tabClosed, this, &AllTabs::tabClosed);
    connect(window, &BrowserTabs::tabMetaChanged, this,
            &AllTabs::tabMetaChanged);
    connect(window, &BrowserTabs::tabBrowserReady, this,
            &AllTabs::tabBrowserReady);
    connect(window, &BrowserTabs::tabResized, this, &AllTabs::tabResized);
  }
  emit windowsChanged();
}

void AllTabs::remove(BrowserTabs* window) {
  if (!windows_.removeOne(window)) return;
  const bool any_private =
      std::any_of(windows_.begin(), windows_.end(),
                  [](BrowserTabs* w) { return w->isPrivate(); });
  if (!any_private && private_context_) {
    for (const DownloadEntry& d : std::as_const(downloads_)) {
      if (d.is_private) cancelDownload(d.id);
    }
    downloads_.removeIf([](const DownloadEntry& d) { return d.is_private; });
    private_context_ = nullptr;
    private_ready_ = false;
  }
  emit windowsChanged();
}

void AllTabs::setCurrent(BrowserTabs* window) {
  const int index = windows_.indexOf(window);
  if (index > 0) windows_.move(index, 0);
}

BrowserTabs* AllTabs::current() const {
  return windows_.isEmpty() ? nullptr : windows_.first();
}

BrowserTabs* AllTabs::forScripts() {
  const auto find = [this]() -> BrowserTabs* {
    for (BrowserTabs* window : std::as_const(windows_)) {
      if (!window->isPrivate()) return window;
    }
    return nullptr;
  };
  BrowserTabs* window = find();
  if (!window && window_maker_) {
    window_maker_();
    window = find();
  }
  return window;
}

BrowserTabs* AllTabs::forAgents() {
  for (BrowserTabs* window : std::as_const(windows_)) {
    if (window->asideTab() && !window->isPrivate()) return window;
  }
  return forScripts();
}

BrowserTab* AllTabs::tabById(int id) const {
  for (BrowserTabs* window : windows_) {
    if (BrowserTab* tab = window->tabById(id)) return tab;
  }
  return nullptr;
}

BrowserTabs* AllTabs::windowOfTab(int id) const {
  for (BrowserTabs* window : windows_) {
    if (window->tabById(id)) return window;
  }
  return nullptr;
}

BrowserTabs* AllTabs::windowOfGroup(int id) const {
  for (BrowserTabs* window : windows_) {
    if (window->groupById(id)) return window;
  }
  return nullptr;
}

QList<BrowserTab*> AllTabs::scriptTabs() const {
  // In the order the windows were opened, whichever is in use.
  QList<BrowserTabs*> windows = windows_;
  std::sort(windows.begin(), windows.end(), [](BrowserTabs* a, BrowserTabs* b) {
    return a->windowId() < b->windowId();
  });
  QList<BrowserTab*> tabs;
  for (BrowserTabs* window : std::as_const(windows)) {
    if (!window->isPrivate()) tabs += window->tabList();
  }
  return tabs;
}

BrowserTab* AllTabs::scriptTabById(int id) const {
  BrowserTabs* window = windowOfTab(id);
  return window && !window->isPrivate() ? window->tabById(id) : nullptr;
}

BrowserTab* AllTabs::tabByTargetId(const QString& targetId) const {
  for (BrowserTab* tab : scriptTabs()) {
    if (tab->targetId() == targetId) return tab;
  }
  return nullptr;
}

void AllTabs::setTabGroup(int tabId, int groupId) {
  BrowserTabs* from = windowOfTab(tabId);
  BrowserTabs* to = groupId ? windowOfGroup(groupId) : from;
  if (!from || !to || from->isPrivate() != to->isPrivate()) return;
  if (from != to) to->takeOver(from, tabId, -1, false);
  to->setTabGroup(tabId, groupId);
}

void AllTabs::addClosed(BrowserTab* tab) {
  closed_tabs_.insert(tab);
  QMetaObject::invokeMethod(
      this, [this, tab]() { reapTab(tab); }, Qt::QueuedConnection);
}

void AllTabs::reapTab(BrowserTab* tab) {
  // |tab| may already be gone; only the set says whether it is still ours.
  if (!closed_tabs_.contains(tab) || tab->referenced()) return;
  closed_tabs_.remove(tab);
  connect(tab, &QObject::destroyed, tab->manager(),
          &BrowserTabs::deleteWhenEmpty, Qt::QueuedConnection);
  tab->deleteLater();
}

void AllTabs::withContext(bool is_private, std::function<void()> ready) {
  if (!is_private || private_ready_) {
    ready();
    return;
  }
  waiting_for_private_.append(std::move(ready));
  if (private_context_) return;

  class Handler : public CefRequestContextHandler {
   public:
    void OnRequestContextInitialized(
        CefRefPtr<CefRequestContext> context) override {
      RegisterChromeSchemeHandler(context);
      AllTabs* all = AllTabs::instance();
      QMetaObject::invokeMethod(
          all,
          [all]() {
            if (!all->private_context_) return;
            all->private_ready_ = true;
            all->setBlockPopups(all->block_popups_);
            all->setTheme(all->theme_);
            for (const auto& run : std::exchange(all->waiting_for_private_, {}))
              run();
          },
          Qt::QueuedConnection);
    }
    IMPLEMENT_REFCOUNTING(Handler);
  };
  // Without a cache path everything stays in memory.
  private_context_ =
      CefRequestContext::CreateContext(CefRequestContextSettings(), new Handler);
}

CefRefPtr<CefRequestContext> AllTabs::context(bool is_private) const {
  return is_private ? private_context_ : CefRequestContext::GetGlobalContext();
}

QList<CefRefPtr<CefRequestContext>> AllTabs::contexts() const {
  QList<CefRefPtr<CefRequestContext>> all{
      CefRequestContext::GetGlobalContext()};
  if (private_ready_) all.append(private_context_);
  return all;
}

void AllTabs::addTo(QList<QJsonObject>& closed, QJsonObject entry) {
  static int next_key = 1;
  entry["key"] = next_key++;
  entry["time"] =
      static_cast<double>(QDateTime::currentMSecsSinceEpoch());
  closed.append(entry);
  if (closed.size() > 100) closed.removeFirst();
}

void AllTabs::setAgentSession(const AgentSession& session) {
  for (AgentSession& known : agents_) {
    if (known.id != session.id) continue;
    known = session;
    updateAgentTabs();
    return;
  }
  agents_.append(session);
  updateAgentTabs();
}

void AllTabs::removeAgentSession(const QString& id) {
  if (agents_.removeIf([&id](const AgentSession& s) { return s.id == id; })) {
    updateAgentTabs();
  }
}

void AllTabs::updateAgentTabs() {
  QSet<int> with_user;
  for (const AgentSession& session : agents_) {
    if (session.state == "working") continue;
    with_user.unite(QSet<int>(session.tab_ids.begin(), session.tab_ids.end()));
  }
  for (BrowserTabs* window : std::as_const(windows_)) {
    for (BrowserTab* tab : window->tabList()) {
      tab->setUserInControl(with_user.contains(tab->id()));
    }
  }
  emit agentsChanged();
}

void AllTabs::setBlockPopups(bool block) {
  block_popups_ = block;
  // Chromium has its own blocker, on by default, that acts before we are asked.
  for (const auto& context : contexts()) {
    context->SetContentSetting("", "", CEF_CONTENT_SETTING_TYPE_POPUPS,
                               block ? CEF_CONTENT_SETTING_VALUE_BLOCK
                                     : CEF_CONTENT_SETTING_VALUE_ALLOW);
  }
}

void AllTabs::setTheme(const QString& theme) {
  theme_ = theme;
  for (const CefRefPtr<CefRequestContext>& context : contexts()) {
    context->SetChromeColorScheme(theme == "dark"    ? CEF_COLOR_VARIANT_DARK
                                  : theme == "light" ? CEF_COLOR_VARIANT_LIGHT
                                                     : CEF_COLOR_VARIANT_SYSTEM,
                                  0);
  }
}

void AllTabs::setDiscardDelay(int ms) {
  discard_delay_ = std::max(0, ms);
  for (BrowserTabs* window : std::as_const(windows_)) {
    for (BrowserTab* tab : window->tabList()) tab->startDiscardTimer();
  }
}

void AllTabs::forceTabsPosition(const QString& position) {
  tabs_position_forced_ = setTabsPosition(position);
}

bool AllTabs::setTabsPosition(const QString& position) {
  const QString next = position.trimmed().toLower();
  if (next != "top" && next != "left") return false;
  if (tabs_position_ == next) return true;
  tabs_position_ = next;
  emit tabsPositionChanged();
  return true;
}

const DownloadEntry* AllTabs::download(qint64 id) const {
  for (const DownloadEntry& d : downloads_) {
    if (d.id == id) return &d;
  }
  return nullptr;
}

bool AllTabs::hasRunningDownloads() const {
  return std::any_of(
      downloads_.begin(), downloads_.end(),
      [](const DownloadEntry& d) { return d.state == "in_progress"; });
}

void AllTabs::updateDownload(const DownloadEntry& entry, BrowserTabs* origin) {
  for (DownloadEntry& d : downloads_) {
    if (d.id != entry.id) continue;
    if (!entry.name.isEmpty()) d.name = entry.name;
    if (!entry.path.isEmpty()) d.path = entry.path;
    if (!entry.state.isEmpty()) d.state = entry.state;
    if (!entry.url.isEmpty()) d.url = entry.url;
    if (!entry.note.isEmpty()) d.note = entry.note;
    d.paused = entry.paused;
    d.received = entry.received;
    d.total = entry.total;
    emit downloadsChanged();
    return;
  }
  if (entry.name.isEmpty()) return;  // an update for one already cleared
  downloads_.prepend(entry);
  emit downloadsChanged();
  emit downloadStarted(origin);
}

void AllTabs::setDownloadCallback(
    qint64 id, CefRefPtr<CefDownloadItemCallback> callback) {
  if (callback) {
    download_callbacks_.insert(id, callback);
  } else {
    download_callbacks_.remove(id);
  }
}

void AllTabs::cancelDownload(qint64 id) {
  if (auto callback = download_callbacks_.take(id)) callback->Cancel();
}

void AllTabs::pauseDownload(qint64 id, bool pause) {
  auto callback = download_callbacks_.value(id);
  if (!callback) return;
  if (pause) {
    callback->Pause();
  } else {
    callback->Resume();
  }
}

void AllTabs::forgetDownload(qint64 id) {
  downloads_.removeIf([id](const DownloadEntry& d) {
    return d.id == id && d.state != "in_progress";
  });
  emit downloadsChanged();
}

void AllTabs::clearFinishedDownloads(bool is_private) {
  downloads_.removeIf([is_private](const DownloadEntry& d) {
    return d.is_private == is_private && d.state != "in_progress";
  });
  emit downloadsChanged();
}
