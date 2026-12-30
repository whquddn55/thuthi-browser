#include "views_window.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>
#include <QSet>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

#include "agent_files.h"
#include "all_tabs.h"
#include "app.h"
#include "ask_engine.h"
#include "browser_import.h"
#include "browser_tab.h"
#include "browser_tabs.h"
#include "include/base/cef_callback.h"
#include "include/cef_component_updater.h"
#include "include/cef_image.h"
#include "include/cef_request_context.h"
#include "include/cef_values.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_display.h"
#include "include/views/cef_fill_layout.h"
#include "include/wrapper/cef_closure_task.h"
#include "pb_bridge.h"
#include "phone_link.h"
#include "site_data.h"
#include "suggestions.h"
#include "tailnet.h"
#include "updater.h"
#include "url_util.h"
#include "user_data.h"
#include "vault.h"

namespace {


constexpr int kTabStripHeight = 40;
constexpr int kToolbarHeight = 46;
constexpr int kResizeBorder = 4;
constexpr int kOverlayMargin = 12;  // transparent room for the panel shadow
constexpr int kAsideHeader = kTabStripHeight + kToolbarHeight;
constexpr int kAsidePadding = 8;    // around the page, inside the frame
constexpr int kAsidePage = 1024;    // the width sites want to look like on a PC

struct Shortcut {
  const char* name;
  int key;  // Windows virtual key code
  bool ctrl;
  bool shift;
  bool alt;
  bool reserved;  // handled before the page can see it
};

constexpr Shortcut kShortcuts[] = {
    {"newWindow", 'N', true, false, false, true},
    {"newPrivateWindow", 'N', true, true, false, true},
    {"newTab", 'T', true, false, false, true},
    {"reopenTab", 'T', true, true, false, true},
    {"closeTab", 'W', true, false, false, true},
    {"closeTab", 0x73, true, false, false, true},     // Ctrl+F4
    {"closeWindow", 'W', true, true, false, true},
    {"nextTab", 0x09, true, false, false, true},      // Ctrl+Tab
    {"previousTab", 0x09, true, true, false, true},
    {"nextTab", 0x22, true, false, false, true},      // Ctrl+PageDown
    {"previousTab", 0x21, true, false, false, true},
    {"tab1", '1', true, false, false, false},
    {"tab2", '2', true, false, false, false},
    {"tab3", '3', true, false, false, false},
    {"tab4", '4', true, false, false, false},
    {"tab5", '5', true, false, false, false},
    {"tab6", '6', true, false, false, false},
    {"tab7", '7', true, false, false, false},
    {"tab8", '8', true, false, false, false},
    {"lastTab", '9', true, false, false, false},
    {"moveTabLeft", 0x21, true, true, false, true},   // Ctrl+Shift+PageUp
    {"moveTabRight", 0x22, true, true, false, true},
    {"tabSearch", 'E', true, true, false, false},
    {"focusAddress", 'L', true, false, false, false},
    {"focusAddress", 'K', true, false, false, false},
    {"focusAddress", 'E', true, false, false, false},
    {"focusAddress", 'D', false, false, true, false},
    {"focusAddress", 0x75, false, false, false, false},  // F6
    {"reload", 'R', true, false, false, false},
    {"reload", 0x74, false, false, false, false},        // F5
    {"hardReload", 'R', true, true, false, false},
    {"hardReload", 0x74, true, false, false, false},
    {"hardReload", 0x74, false, true, false, false},
    {"back", 0x25, false, false, true, false},
    {"forward", 0x27, false, false, true, false},
    {"home", 0x24, false, false, true, false},          // Alt+Home
    {"openFile", 'O', true, false, false, false},
    {"savePage", 'S', true, false, false, false},
    {"capture", 'S', true, true, false, false},
    {"find", 'F', true, false, false, false},
    {"findNext", 0x72, false, false, false, false},      // F3
    {"findPrevious", 0x72, false, true, false, false},
    {"findNext", 'G', true, false, false, false},
    {"findPrevious", 'G', true, true, false, false},
    {"mute", 'M', true, false, false, false},
    {"print", 'P', true, false, false, false},
    {"favorite", 'D', true, false, false, false},
    {"favoriteAll", 'D', true, true, false, false},
    {"favorites", 'O', true, true, false, false},
    {"favoritesBar", 'B', true, true, false, false},
    {"history", 'H', true, false, false, false},
    {"downloads", 'J', true, false, false, false},
    {"viewSource", 'U', true, false, false, false},
    {"zoomIn", 0xBB, true, false, false, false},         // Ctrl+=
    {"zoomIn", 0xBB, true, true, false, false},
    {"zoomIn", 0x6B, true, false, false, false},
    {"zoomOut", 0xBD, true, false, false, false},
    {"zoomOut", 0x6D, true, false, false, false},
    {"zoomReset", '0', true, false, false, false},
    {"zoomReset", 0x60, true, false, false, false},
    {"devTools", 0x7B, false, false, false, false},      // F12
    {"devTools", 'I', true, true, false, false},
    {"devTools", 'J', true, true, false, false},
    {"fullscreen", 0x7A, false, false, false, true},     // F11
    {"menu", 'F', false, false, true, false},            // Alt+F
    {"clearData", 0x2E, true, true, false, false},       // Ctrl+Shift+Delete
    {"agents", 'A', true, true, false, false},
    {"fillLogin", 'L', true, true, false, false},
};

// Keys an open menu needs while the page behind it keeps focus.
constexpr int kOverlayKeyBase = 1000;
constexpr int kEscapeKey = 0x1B;
constexpr std::pair<int, const char*> kOverlayKeys[] = {
    {0x26, "ArrowUp"}, {0x28, "ArrowDown"}, {0x24, "Home"},
    {0x23, "End"},     {0x0D, "Enter"},
};

int panelWidth(const QString& type) {
  if (type == "tab") return 248;
  if (type == "group") return 288;
  if (type == "main") return 320;
  if (type == "fullscreen") return 320;
  if (type == "print" || type == "prompt" || type == "favedit" ||
      type == "cleardata" || type == "logins" || type == "savelogin" ||
      type == "translate" || type == "update") {
    return 360;
  }
  if (type == "favfolder" || type == "capture") return 280;
  if (type == "pages") return 320;
  if (type == "favmenu") return 248;
  return 380;
}

// Lists that go with what is typed elsewhere and leave the keyboard there.
bool isSuggest(const QString& type) {
  return type == "suggest" || type == "fill";
}

bool isInternalUiUrl(const QString& url) {
  return url.startsWith("thb://chrome/") || url == "about:blank";
}

QString paramString(const QJsonObject& p, const char* key) {
  const QJsonValue v = p.value(key);
  if (v.isString()) return v.toString();
  if (v.isDouble()) return QString::number(v.toInt());
  if (v.isBool()) return v.toBool() ? "true" : "false";
  return QString();
}

int paramInt(const QJsonObject& p, const char* key, int def = -1) {
  const QJsonValue v = p.value(key);
  if (v.isDouble()) return v.toInt(def);
  if (v.isString()) {
    bool ok = false;
    const int n = v.toString().toInt(&ok);
    return ok ? n : def;
  }
  return def;
}

bool paramBool(const QJsonObject& p, const char* key) {
  const QJsonValue v = p.value(key);
  if (v.isBool()) return v.toBool();
  const QString s = paramString(p, key).trimmed().toLower();
  return s == "1" || s == "true" || s == "on" || s == "yes";
}

// Opens |path| with its default application, or shows it in the file manager.
void OpenInDesktop(const QString& path, bool reveal) {
#if defined(Q_OS_WIN)
  const QString native = QDir::toNativeSeparators(path);
  if (reveal) {
    QProcess::startDetached("explorer.exe", {"/select,", native});
  } else {
    QProcess::startDetached("explorer.exe", {native});
  }
#elif defined(Q_OS_MACOS)
  QProcess::startDetached("open",
                          reveal ? QStringList{"-R", path} : QStringList{path});
#else
  QProcess::startDetached("xdg-open",
                          {reveal ? QFileInfo(path).absolutePath() : path});
#endif
}

QJsonObject errorReply(const QString& message) {
  QJsonObject o;
  o["ok"] = false;
  o["error"] = message;
  return o;
}

QString shownTitle(const BrowserTab* tab) {
  if (!tab->title().isEmpty()) return tab->title();
  return tab->url().isEmpty() || tab->url() == kNewTabUrl
             ? QStringLiteral("새 탭")
             : tab->url();
}

// Tells when a panel got another size, once it is done with it.
class LayoutWatcher : public CefPanelDelegate {
 public:
  explicit LayoutWatcher(std::function<void()> changed)
      : changed_(std::move(changed)) {}
  void OnLayoutChanged(CefRefPtr<CefView> view,
                       const CefRect& new_bounds) override {
    QMetaObject::invokeMethod(QCoreApplication::instance(), changed_,
                              Qt::QueuedConnection);
  }

 private:
  const std::function<void()> changed_;
  IMPLEMENT_REFCOUNTING(LayoutWatcher);
};

// What takes longer than a request of a page may. The page gets a number and
// asks for the outcome with it.
QHash<int, QJsonObject> g_operations;  // empty while under way

int StartOperation() {
  static int next = 1;
  g_operations.insert(next, QJsonObject());
  return next++;
}

void FinishOperation(int id, bool ok, const QString& error = QString()) {
  QJsonObject result;
  result["ok"] = true;
  result["done"] = true;
  result["success"] = ok;
  if (!error.isEmpty()) result["message"] = error;
  g_operations.insert(id, result);
}

// Sites whose logins the user did not want to keep, until the browser ends.
QSet<QString> g_declined;

// Fetches what translating takes and the engine does not bring along.
class TranslatorUpdate : public CefComponentUpdateCallback {
 public:
  explicit TranslatorUpdate(int operation) : operation_(operation) {}
  void OnComplete(const CefString& component_id,
                  cef_component_update_error_t error) override {
    FinishOperation(operation_, error == CEF_COMPONENT_UPDATE_ERROR_NONE);
  }

 private:
  const int operation_;
  IMPLEMENT_REFCOUNTING(TranslatorUpdate);
};
constexpr char kTranslatorId[] = "lbimbicckdokpoicboneldipejkhjgdg";

}  // namespace

namespace {

QList<ViewsWindow*> g_windows;  // in the order they were opened
bool g_quitting = false;

struct ClosedWindow {
  QJsonObject session;
  qint64 time;
};
QList<ClosedWindow> g_just_closed;
// The windows to come back to once no normal one is left.
QJsonArray g_last_sessions;

qint64 Now() { return QDateTime::currentMSecsSinceEpoch(); }

}  // namespace

void ViewsWindow::start(const QStringList& urls, bool is_private,
                        bool restore_tabs) {
  UserData* data = UserData::instance();
  data->load();
  data->applySettings();
  // For one run only; the saved choice stays as it is.
  PbBridge::instance()->setEnabled(
      qEnvironmentVariableIsSet("CB_PARALLEL_BROWSER")
          ? qEnvironmentVariableIntValue("CB_PARALLEL_BROWSER")
          : data->settings().parallel_browser);
  data->setSession(&ViewsWindow::openSessions, []() -> QJsonObject {
    for (ViewsWindow* window : std::as_const(g_windows)) {
      if (window->tabs_ == AllTabs::instance()->current()) {
        return window->geometryJson();
      }
    }
    return UserData::instance()->savedGeometry();
  });
  AllTabs::instance()->setWindowMaker([]() { open(WindowOptions()); });
  connect(PhoneLink::instance(), &PhoneLink::pageReceived,
          AllTabs::instance(), &ViewsWindow::showFromPhone);
  PhoneLink::instance()->start();
  Tailnet::instance()->start();
  if (qEnvironmentVariableIsSet("CB_UPDATE_RESTART")) {
    // For scripts/try-update.mjs: as if the user pressed the button at once.
    connect(Updater::instance(), &Updater::changed, AllTabs::instance(), []() {
      if (g_quitting || !Updater::instance()->ready()) return;
      Updater::instance()->openAgain();
      quit();
    });
  }
  Updater::instance()->start();

  WindowOptions options;
  options.is_private = is_private;
  const QJsonArray saved =
      (data->settings().restore_tabs || restore_tabs) && !is_private
          ? data->savedWindows()
          : QJsonArray();
  for (int i = 0; i < saved.size() - 1; ++i) {
    options.session = saved.at(i).toObject();
    open(options);
  }
  if (!saved.isEmpty()) options.session = saved.last().toObject();
  options.urls = urls;
  open(options);
}

// Behind what the user is looking at, and says so.
void ViewsWindow::showFromPhone(const QString& url, const QString& title) {
  BrowserTabs* tabs = AllTabs::instance()->forScripts();
  if (g_quitting || !tabs) return;
  TabOptions options;
  options.activate = false;
  const BrowserTab* tab = tabs->openTab(url, options);
  for (ViewsWindow* window : std::as_const(g_windows)) {
    if (window->tabs_ != tabs || !tab) continue;
    if (window->overlay_type_.isEmpty() || window->overlay_passive_) {
      window->showOverlay("phonepage",
                          QJsonObject{{"tabId", tab->id()},
                                      {"title", title.isEmpty() ? url : title}},
                          true);
    }
  }
}

void ViewsWindow::open(const WindowOptions& options) {
  AllTabs::instance()->withContext(options.is_private, [options]() {
    if (g_quitting) return;
    ViewsWindow* window = new ViewsWindow(options);
    CefWindow::CreateTopLevelWindow(CefRefPtr<CefWindowDelegate>(window));
  });
}

void ViewsWindow::quit() {
  if (g_quitting) return;
  // Save while the windows are all there.
  UserData::instance()->stopSaving();
  g_quitting = true;
  for (ViewsWindow* window : QList<ViewsWindow*>(g_windows)) {
    if (window->window_) window->window_->Close();
  }
}

void ViewsWindow::shortcut(const QString& name) {
  ViewsWindow* front = nullptr;
  for (ViewsWindow* window : std::as_const(g_windows)) {
    if (!window->window_ || window->shutting_down_) continue;
    if (!front || window->window_->IsActive()) front = window;
  }
  if (!front) return;
  if (name == "settings") {
    front->tabs_->createTab(kSettingsUrl);
  } else {
    front->runShortcut(name);
  }
}

QJsonObject ViewsWindow::answer(int browser_id, const QString& path,
                                const QJsonObject& params) {
  for (ViewsWindow* window : std::as_const(g_windows)) {
    if (window->ownsBrowser(browser_id)) {
      return window->handleChromeApi(path, params,
                                     window->tabOfBrowser(browser_id));
    }
  }
  return errorReply("no such window");
}

bool ViewsWindow::ownsBrowser(int browser_id) const {
  for (const auto& ui : {top_ui_, sidebar_ui_, aside_ui_, overlay_ui_}) {
    if (ui && ui->browserId() == browser_id) return true;
  }
  return tabOfBrowser(browser_id) != nullptr;
}

BrowserTab* ViewsWindow::tabOfBrowser(int browser_id) const {
  for (BrowserTab* tab : tabs_->tabList()) {
    if (tab->browser() && tab->browser()->GetIdentifier() == browser_id) {
      return tab;
    }
  }
  return nullptr;
}

ViewsWindow::ViewsWindow(const WindowOptions& options)
    : options_(options),
      tabs_(new BrowserTabs(options.is_private, AllTabs::instance())),
      link_address_(this),
      searches_(this) {
  g_windows.append(this);
  AllTabs* all = AllTabs::instance();
  UserData* data = UserData::instance();
  // As large as the window in use, or the last one of the previous run.
  QJsonObject geometry = options.session;
  if (geometry.isEmpty()) {
    geometry = data->savedGeometry();
    for (ViewsWindow* window : std::as_const(g_windows)) {
      if (window != this && window->tabs_ == all->current()) {
        geometry = window->sessionJson();
      }
    }
  }
  window_width_ = std::clamp(geometry.value("width").toInt(1200), 480, 7680);
  window_height_ = std::clamp(geometry.value("height").toInt(800), 320, 4320);
  window_maximized_ =
      geometry.value("maximized").toBool() && !options.take_tab;

  all->add(tabs_);
  connect(data, &UserData::changed, this, &ViewsWindow::notifyUi);
  connect(data, &UserData::settingsChanged, this,
          &ViewsWindow::setChromeRowHeight);
  connect(all, &AllTabs::windowsChanged, this, &ViewsWindow::notifyUi);
  connect(all, &AllTabs::agentsChanged, this, &ViewsWindow::notifyUi);
  connect(all, &AllTabs::downloadsChanged, this, &ViewsWindow::notifyUi);
  connect(all, &AllTabs::downloadStarted, this, [this](BrowserTabs* origin) {
    if (origin == tabs_ && overlay_type_.isEmpty()) {
      showOverlay("downloads", QJsonObject(), true);
    }
  });
  connect(all, &AllTabs::tabsPositionChanged, this, [this, data]() {
    scheduleApplyLayout();
    data->save();
  });
  BrowserTabs* tabs = tabs_;
  connect(tabs, &BrowserTabs::tabsChanged, this, [this, data]() {
    scheduleUpdateContent();
    notifyUi();
    updateTitle();
    data->save();
  });
  connect(tabs, &BrowserTabs::closeRequested, this, [this]() {
    if (window_) window_->Close();
  });
  connect(tabs, &BrowserTabs::windowRequested, this,
          [](const QString& url, bool is_private) {
            WindowOptions wanted;
            wanted.is_private = is_private;
            wanted.urls = {url};
            open(wanted);
          });
  connect(tabs, &BrowserTabs::windowReopened, this,
          [](const QJsonObject& session) {
            WindowOptions wanted;
            wanted.session = session;
            open(wanted);
          });
  connect(tabs, &BrowserTabs::activeChanged, this,
          &ViewsWindow::scheduleUpdateContent);
  connect(tabs, &BrowserTabs::activeMetaChanged, this, &ViewsWindow::notifyUi);
  connect(tabs, &BrowserTabs::asideChanged, this, [this]() {
    showSelectedAside();
    // The page that had the focus may be gone.
    if (aside_open_) aside_ui_view_->RequestFocus();
    syncPrompt();
    notifyUi();
  });
  connect(tabs, &BrowserTabs::asideRequested, this, &ViewsWindow::openAside);
  // Later: this comes from within the page's key event.
  connect(
      tabs, &BrowserTabs::asideEscaped, this, [this]() { closeAside(); },
      Qt::QueuedConnection);
  connect(tabs, &BrowserTabs::groupsChanged, this, [this, data]() {
    notifyUi();
    data->save();
  });
  connect(tabs, &BrowserTabs::tabCreated, this,
          [this](int) { updateContent(); });
  connect(tabs, &BrowserTabs::tabArrived, this,
          [this](int) { updateContent(); });
  connect(tabs, &BrowserTabs::tabBrowserReady, this, [this](int id) {
    scheduleUpdateContent();
    if (focus_content_ && !aside_open_ && id == tabs_->activeTabId()) {
      focusContent();
    }
  });
  connect(tabs, &BrowserTabs::tabMetaChanged, this, [this, data](int id) {
    BrowserTab* tab = tabs_->tabById(id);
    if (!tab || tab->loading() || tab->isAside() || tab->discarded() ||
        !tab->arrived()) {
      return;
    }
    if (!tabs_->isPrivate() && !isInternalUiUrl(tab->url())) {
      data->recordVisit(tab->url(), tab->title(), tab->noteVisit());
    }
  });
  connect(tabs, &BrowserTabs::tabFocused, this, [this](int id) {
    const BrowserTab* focused = tabs_->tabById(id);
    if (focused && focused->isAside()) {
      if (!aside_open_) return;
      aside_ui_->ExecuteJavaScript("window.thbBlur&&thbBlur()");
      if (overlay_type_ != "prompt") closeOverlay();
      return;
    }
    if (aside_open_) return;  // passing by on its way to the panel
    // Focus may only be passing through on its way to the address bar, which
    // has to keep its caret then.
    if (!focus_content_ && chrome_asked_.isValid() &&
        chrome_asked_.elapsed() < 300) {
      return;
    }
    // The chrome page cannot tell by itself, see KeepKeyboardReady().
    if (top_ui_) top_ui_->ExecuteJavaScript("window.thbBlur&&thbBlur()");
    // Clicking the page dismisses menus, but not questions the page asked.
    if (overlay_type_ == "prompt") return;
    if (overlay_keeps_focus_ && overlay_opened_.elapsed() < 300) return;
    // A focus request made just before the menu opened may only arrive now;
    // that is not the user leaving the menu.
    if (!overlay_type_.isEmpty() && !overlay_passive_ &&
        overlay_opened_.elapsed() < 300) {
      if (top_ui_view_ && top_ui_view_->IsVisible()) {
        top_ui_view_->RequestFocus();
      }
      return;
    }
    if (overlay_type_.isEmpty()) return;
    focus_content_ = true;  // the user clicked the page
    overlay_focused_ = false;
    overlay_keeps_focus_ = true;
    QTimer::singleShot(0, this, [this]() {
      if (overlay_type_ != "prompt") closeOverlay();
    });
  });
  connect(tabs, &BrowserTabs::tabFocusLost, this, [this, tabs](int id) {
    if (id == tabs->activeTabId() && !aside_open_) refocus();
  });
  connect(tabs, &BrowserTabs::promptsChanged, this,
          [this](int) { syncPrompt(); });
  connect(tabs, &BrowserTabs::loginField, this, &ViewsWindow::offerToFill);
  tabs->setKeyTaker([this](int id, int key) {
    return id == tabs_->activeTabId() && takeFillKey(key);
  });
  connect(tabs, &BrowserTabs::loginMade, this, &ViewsWindow::offerToSave);
  connect(Vault::instance(), &Vault::changed, this, &ViewsWindow::notifyUi);
  connect(Updater::instance(), &Updater::changed, this,
          &ViewsWindow::notifyUi);
  connect(PhoneLink::instance(), &PhoneLink::changed, this,
          &ViewsWindow::notifyUi);
  connect(Tailnet::instance(), &Tailnet::changed, this,
          &ViewsWindow::notifyUi);
  connect(tabs, &BrowserTabs::textsToTranslate, this,
          [this](int id, const QString& frame, const QString& json) {
            BrowserTab* tab = tabs_->tabById(id);
            ensureOverlay();
            if (!tab || !overlay_ui_) return;
            QJsonObject work = QJsonDocument::fromJson(json.toUtf8()).object();
            work["tab"] = id;
            work["frame"] = frame;
            work["from"] = tab->translation().from;
            work["to"] = tab->translation().to;
            overlay_ui_->ExecuteJavaScript(
                "window.thbTranslate&&thbTranslate(" +
                QString::fromUtf8(
                    QJsonDocument(work).toJson(QJsonDocument::Compact)) +
                ")");
          });
  connect(tabs, &BrowserTabs::findChanged, this, &ViewsWindow::notifyUi);
  connect(tabs, &BrowserTabs::fullscreenRequested, this, [this](bool on) {
    if (page_fullscreen_ == on) return;
    page_fullscreen_ = on;
    if (window_) window_->SetFullscreen(on || fullscreen_);
    updateFullscreenChrome();
    if (on) {
      window_->SetAccelerator(kOverlayKeyBase, kEscapeKey, false, false, false,
                              true);
      showOverlay("fullscreen", QJsonObject(), true);
    } else {
      if (overlay_type_ == "fullscreen") closeOverlay();
      window_->RemoveAccelerator(kOverlayKeyBase);
    }
  });
  connect(tabs, &BrowserTabs::copyRequested, this,
          [this](const QString& text) { copyText(text); });
  connect(tabs, &BrowserTabs::imageCopyRequested, this,
          &ViewsWindow::copyImage);
  connect(tabs, &BrowserTabs::linkPointed, this, &ViewsWindow::showLink);
  connect(tabs, &BrowserTabs::somethingDragged, this, [this]() {
    for (const auto& ui : {top_ui_, sidebar_ui_}) {
      if (ui) ui->ExecuteJavaScript("window.thbCarrying&&thbCarrying()");
    }
  });
  connect(tabs, &BrowserTabs::activeChanged, this,
          [this]() { link_address_.hide(); });
  connect(tabs, &BrowserTabs::searchRequested, this,
          [this](const QString& text) {
            tabs_->createTab(SearchUrl(
                text, UserData::instance()->settings().search_engine));
          });
  connect(tabs, &BrowserTabs::shortcut, this, &ViewsWindow::runShortcut);
  connect(PbBridge::instance(), &PbBridge::changed, this,
          &ViewsWindow::notifyUi);
  // The tab destroys its view itself; see DestroyBrowserView().
  connect(tabs, &BrowserTabs::tabWillLeave, this, [this](int id) {
    BrowserTab* tab = tabs_->tabById(id);
    CefRefPtr<CefBrowserView> view = tab ? tab->browserView() : nullptr;
    if (!view) return;
    for (int i = content_views_.size() - 1; i >= 0; --i) {
      if (content_views_.at(i)->IsSame(view)) content_views_.removeAt(i);
    }
    if (shown_view_ && shown_view_->IsSame(view)) shown_view_ = nullptr;
  });
}

ViewsWindow::~ViewsWindow() = default;

bool ViewsWindow::Release() const {
  if (ref_count_.fetch_sub(1) == 1 && destroyed_) {
    // CEF is done with it. Not from inside this call, though.
    QMetaObject::invokeMethod(
        const_cast<ViewsWindow*>(this),
        [this]() {
          if (ref_count_.load() == 0) const_cast<ViewsWindow*>(this)->deleteLater();
        },
        Qt::QueuedConnection);
  }
  return false;
}

void ViewsWindow::OnWindowCreated(CefRefPtr<CefWindow> window) {
  window_ = window;
  SetAppIcon(window);
  buildUi();
  registerAccelerators();
  placeWindow();
  window->Show();

  if (!options_.session.isEmpty()) tabs_->restoreSession(options_.session);
  for (const QString& url : options_.urls) tabs_->createTab(url);
  if (options_.take_tab) {
    tabs_->takeOver(AllTabs::instance()->windowOfTab(options_.take_tab),
                    options_.take_tab, -1, true);
  }
  if (tabs_->tabList().isEmpty()) openNewTab();
}

bool ViewsWindow::onScreen(const CefRect& bounds) {
  CefRefPtr<CefDisplay> display =
      CefDisplay::GetDisplayMatchingBounds(bounds, false);
  if (!display) return false;
  const CefRect area = display->GetWorkArea();
  // Enough of the title bar to drag it.
  return bounds.y >= area.y && bounds.y + 40 <= area.y + area.height &&
         bounds.x + bounds.width >= area.x + 120 &&
         bounds.x + 120 <= area.x + area.width;
}

void ViewsWindow::placeWindow() {
  CefRect bounds(0, 0, window_width_, window_height_);
  bool placed = false;
  if (options_.has_place) {
    bounds.x = options_.place.x;
    bounds.y = options_.place.y;
    placed = onScreen(bounds);
  } else if (options_.session.contains("x")) {
    bounds.x = options_.session.value("x").toInt();
    bounds.y = options_.session.value("y").toInt();
    placed = onScreen(bounds);
  } else {
    for (ViewsWindow* other : std::as_const(g_windows)) {
      if (other == this || !other->window_ ||
          other->tabs_ != AllTabs::instance()->current()) {
        continue;
      }
      // Next to the window in use, so that both can be seen.
      const CefRect from = other->window_->GetBounds();
      bounds.x = from.x + 32;
      bounds.y = from.y + 32;
      placed = onScreen(bounds);
    }
  }
  if (placed) {
    window_->SetBounds(bounds);
  } else {
    window_->CenterWindow(CefSize(window_width_, window_height_));
  }
  if (window_maximized_) window_->Maximize();
}

QJsonObject ViewsWindow::sessionJson() const {
  QJsonObject o = tabs_->sessionJson();
  const QJsonObject geometry = geometryJson();
  for (auto it = geometry.begin(); it != geometry.end(); ++it) {
    o[it.key()] = it.value();
  }
  return o;
}

// Without the tabs: this is saved for private windows too.
QJsonObject ViewsWindow::geometryJson() const {
  QJsonObject o;
  if (window_ && !window_maximized_ && !window_->IsFullscreen()) {
    const CefPoint at = window_->GetPosition();
    o["x"] = at.x;
    o["y"] = at.y;
  }
  o["width"] = window_width_;
  o["height"] = window_height_;
  o["maximized"] = window_maximized_;
  return o;
}

QJsonArray ViewsWindow::openSessions() {
  QJsonArray sessions;
  for (ViewsWindow* window : std::as_const(g_windows)) {
    if (window->tabs_->isPrivate() || window->shutting_down_) continue;
    sessions.append(window->sessionJson());
  }
  return sessions.isEmpty() ? g_last_sessions : sessions;
}

void ViewsWindow::relaunch(const QStringList& urls, bool new_window,
                           bool is_private) {
  if (g_quitting) return;
  ViewsWindow* found = nullptr;
  for (BrowserTabs* tabs : AllTabs::instance()->windows()) {
    if (tabs->isPrivate() != is_private || found) continue;
    for (ViewsWindow* window : std::as_const(g_windows)) {
      if (window->tabs_ == tabs && window->window_ && !window->shutting_down_) {
        found = window;
      }
    }
  }
  if (!found || new_window || (is_private && urls.isEmpty())) {
    WindowOptions options;
    options.is_private = is_private;
    options.urls = urls;
    open(options);
    return;
  }
  for (const QString& url : urls) found->tabs_->createTab(url);
  if (urls.isEmpty()) found->openNewTab();
  if (found->window_->IsMinimized()) found->window_->Restore();
  found->window_->Activate();
  found->window_->BringToTop();
}

bool ViewsWindow::GetLinuxWindowProperties(
    CefRefPtr<CefWindow> window, CefLinuxWindowProperties& properties) {
  CefString(&properties.wayland_app_id) = "thuthi-browser";
  CefString(&properties.wm_class_class) = "thuthi-browser";
  CefString(&properties.wm_class_name) = "thuthi-browser";
  CefString(&properties.wm_role_name) = "browser";
  return true;
}

bool ViewsWindow::CanClose(CefRefPtr<CefWindow> window) {
  if (shutting_down_) return true;
  // Agents at work here go on in another window.
  for (ViewsWindow* other : std::as_const(g_windows)) {
    if (g_quitting || other == this || other->shutting_down_ ||
        !other->window_ || other->tabs_->isPrivate() || tabs_->isPrivate()) {
      continue;
    }
    closeAside();
    while (BrowserTab* tab = tabs_->asideTab()) {
      other->tabs_->takeOver(tabs_, tab->id(), -1, false);
    }
    break;
  }
  // Save while the tabs still exist; closing browsers must not empty the list.
  const QJsonObject session = sessionJson();
  shutting_down_ = true;
  tabs_->setShuttingDown(true);
  if (g_quitting) return true;
  if (tabs_->isPrivate()) {
    if (g_windows.size() == 1) UserData::instance()->stopSaving();
    return true;
  }
  g_just_closed.removeIf(
      [](const ClosedWindow& w) { return Now() - w.time > 2000; });
  g_just_closed.append({session, Now()});
  // With the last window goes the browser, and it comes back with this window
  // and those that closed right before: logging out closes all of them.
  g_last_sessions = QJsonArray();
  for (const ClosedWindow& w : std::as_const(g_just_closed)) {
    if (!w.session.value("tabs").toArray().isEmpty()) {
      g_last_sessions.append(w.session);
    }
  }
  if (g_windows.size() == 1) {
    UserData::instance()->stopSaving();
  } else {
    if (!session.value("tabs").toArray().isEmpty()) {
      AllTabs::instance()->addRecentlyClosed(session);
    }
    UserData::instance()->save();
  }
  return true;
}

void ViewsWindow::OnWindowActivationChanged(CefRefPtr<CefWindow> window,
                                            bool active) {
  if (!active || shutting_down_) return;
  AllTabs::instance()->setCurrent(tabs_);
  if (std::exchange(yielding_, false)) refocus();
}

void ViewsWindow::updateTitle() {
  if (!window_ || shutting_down_) return;
  const BrowserTab* tab = tabs_->activeTab();
  QString title = tab && !isInternalUiUrl(tab->url()) ? tab->title() : QString();
  if (!title.isEmpty()) title += " - ";
  title += tabs_->isPrivate() ? QStringLiteral("thuthi-browser 시크릿")
                              : QStringLiteral("thuthi-browser");
  if (title == title_) return;
  title_ = title;
  window_->SetTitle(title.toStdString());
}

void ViewsWindow::OnWindowBoundsChanged(CefRefPtr<CefWindow> window,
                                        const CefRect& new_bounds) {
  if (!window_ || shutting_down_) return;
  window_maximized_ = window->IsMaximized();
  if (!window_maximized_ && !window->IsFullscreen() && !fullscreen_ &&
      !page_fullscreen_) {
    window_width_ = new_bounds.width;
    window_height_ = new_bounds.height;
  }
  updateFrame();
  notifyUi();
  UserData::instance()->save();
  if (!overlay_type_.isEmpty() && !overlay_passive_ &&
      overlay_type_ != "prompt") {
    closeOverlay();
  }
}

void ViewsWindow::registerAccelerators() {
  int id = 1;
  for (const Shortcut& s : kShortcuts) {
#if defined(Q_OS_MACOS)
    // Control and Option with a letter edit text there. The menu has these with
    // Command.
    if (s.alt || s.key > 0xB0 || (s.key >= '0' && s.key <= 'Z') ||
        (s.key >= 0x60 && s.key < 0x70)) {
      ++id;
      continue;
    }
#endif
    // An open menu owns the keyboard, so nothing goes to the page first.
    window_->SetAccelerator(id++, s.key, s.shift, s.ctrl, s.alt,
                            s.reserved || (!overlay_type_.isEmpty() &&
                                           !isSuggest(overlay_type_)));
  }
}

bool ViewsWindow::OnAccelerator(CefRefPtr<CefWindow> window, int command_id) {
  if (command_id == kOverlayKeyBase) {  // Escape
    if (!overlay_type_.isEmpty() && overlay_type_ != "fullscreen") {
      if (overlay_type_ == "prompt") {
        if (BrowserTab* tab = frontTab()) {
          if (!tab->prompts().isEmpty()) {
            tab->dismissPrompt(tab->prompts().first().id);
          }
        }
        return true;
      }
      closeOverlay();
      if (focus_content_) focusContent();
    } else if (page_fullscreen_) {
      BrowserTab* tab = tabs_->activeTab();
      if (tab && tab->browser()) {
        tab->browser()->GetHost()->ExitFullscreen(true);
      }
    }
    return true;
  }
  if (command_id > kOverlayKeyBase) {
    const int index = command_id - kOverlayKeyBase - 1;
    if (index < static_cast<int>(std::size(kOverlayKeys)) && overlay_ui_) {
      overlay_ui_->ExecuteAsUser(
          QStringLiteral("window.thbKey&&thbKey('%1')")
              .arg(QLatin1String(kOverlayKeys[index].second)));
    }
    return true;
  }
  if (command_id < 1 || command_id > static_cast<int>(std::size(kShortcuts))) {
    return false;
  }
  runShortcut(QLatin1String(kShortcuts[command_id - 1].name));
  return true;
}

void ViewsWindow::runShortcut(const QString& name) {
  BrowserTabs* tabs = tabs_;
  BrowserTab* active = tabs->activeTab();
  const QString open_panel = overlay_passive_ ? QString() : overlay_type_;
  if (!open_panel.isEmpty() && open_panel != "prompt") closeOverlay();
  if (name == "agents") {
    toggleAside();
    return;
  }
  if (aside_open_) {
    if (runAsideShortcut(name)) return;
    closeAside();
  }
  const auto toggle_panel = [&](const char* type) {
    if (open_panel != QLatin1String(type)) showOverlay(type, QJsonObject());
  };

  if (name == "newTab") {
    openNewTab();
  } else if (name == "newWindow" || name == "newPrivateWindow") {
    WindowOptions options;
    options.is_private = name == "newPrivateWindow";
    open(options);
  } else if (name == "reopenTab") {
    tabs->reopenClosedTab();
  } else if (name == "closeTab") {
    if (active) tabs->closeTabById(active->id());
  } else if (name == "closeWindow") {
    if (window_) window_->Close();
  } else if (name == "nextTab") {
    tabs->activateRelative(1);
  } else if (name == "previousTab") {
    tabs->activateRelative(-1);
  } else if (name == "lastTab") {
    tabs->setActiveIndex(tabs->stripCount() - 1);
  } else if (name == "moveTabLeft" || name == "moveTabRight") {
    if (active) {
      tabs->moveTabById(active->id(),
                        tabs->activeIndex() + (name == "moveTabLeft" ? -1 : 1));
    }
  } else if (name.startsWith("tab") && name.size() == 4) {
    tabs->setActiveIndex(name.at(3).digitValue() - 1);
  } else if (name == "focusAddress") {
    focusAddress();
  } else if (name == "reload" || name == "hardReload") {
    if (active) tabs->reloadTab(active->id(), name == "hardReload");
  } else if (name == "back") {
    tabs->goBack();
  } else if (name == "forward") {
    tabs->goForward();
  } else if (name == "home") {
    focus_content_ = false;
    tabs->navigate(kNewTabUrl);
    focusAddress();
  } else if (name == "openFile") {
    openFile();
  } else if (name == "savePage") {
    savePage(PageFile::kPage);
  } else if (name == "favoriteAll") {
    favoriteAll();
  } else if (name == "find") {
    openFind();
  } else if (name == "findNext" || name == "findPrevious") {
    if (tabs->findText().isEmpty()) {
      openFind();
    } else {
      tabs->findNext(name == "findNext");
    }
  } else if (name == "mute") {
    if (active) active->setMuted(!active->muted());
  } else if (name == "print" || name == "capture" || name == "translate") {
    toggle_panel(name.toLatin1().constData());
  } else if (name == "tabSearch") {
    toggle_panel("tabsearch");
  } else if (name == "favorite") {
    if (open_panel != "favedit") editFavorite();
  } else if (name == "favoritesBar") {
    UserData* data = UserData::instance();
    data->setSetting("favoritesBar",
                     data->settings().favorites_bar ? "0" : "1");
  } else if (name == "favorites" || name == "history" || name == "downloads") {
    toggle_panel(name.toLatin1().constData());
  } else if (name == "menu") {
    toggle_panel("main");
  } else if (name == "viewSource") {
    if (active && !isInternalUiUrl(active->url())) {
      tabs->createTab("view-source:" + active->url());
    }
  } else if (name == "zoomIn" || name == "zoomOut" || name == "zoomReset") {
    if (active && active->browser()) {
      active->browser()->GetHost()->Zoom(
          name == "zoomIn"    ? CEF_ZOOM_COMMAND_IN
          : name == "zoomOut" ? CEF_ZOOM_COMMAND_OUT
                              : CEF_ZOOM_COMMAND_RESET);
      notifyUi();
    }
  } else if (name == "devTools") {
    if (active) active->toggleDevTools();
  } else if (name == "fullscreen") {
    setFullscreen(!fullscreen_);
  } else if (name == "clearData") {
    toggle_panel("cleardata");
  } else if (name == "fillLogin") {
    if (open_panel != "logins") fillLoginShortcut();
  }
}

void ViewsWindow::openNewTab() {
  closeAside();
  // The address bar is where the user types next, so it takes focus before the
  // tabs change. Otherwise hiding the old page hands focus to the new one, which
  // then swallows the first characters.
  focus_content_ = false;
  if (top_ui_view_ && top_ui_view_->IsVisible()) top_ui_view_->RequestFocus();
  tabs_->createTab(UserData::instance()->settings().new_tab_blank
                       ? "about:blank"
                       : kNewTabUrl);
  focusAddress();
}

void ViewsWindow::yieldFocus() {
  yielding_ = true;
  // The window manager may not have let the other one come to the front.
  QTimer::singleShot(500, this, [this]() {
    if (yielding_ && window_ && window_->IsActive()) {
      yielding_ = false;
      refocus();
    }
  });
}

void ViewsWindow::focusContent() {
  if (aside_open_) {
    BrowserTab* tab = tabs_->asideTab();
    if (tab && tab->browserView()) tab->browserView()->RequestFocus();
    return;
  }
  focus_content_ = true;
  if (peek_chrome_) {
    peek_chrome_ = false;
    updateFullscreenChrome();
  }
  if (top_ui_) top_ui_->ExecuteJavaScript("window.thbBlur&&thbBlur()");
  BrowserTab* tab = tabs_->activeTab();
  if (!tab || !tab->browserView() || yielding_) return;
  tab->browserView()->RequestFocus();
}

void ViewsWindow::refocus() {
  if (!window_ || !top_ui_view_ || yielding_) return;
  if (!focus_content_) {
    focusAddress();
    return;
  }
  // The view still counts as focused, so focus has to leave it first.
  top_ui_view_->RequestFocus();
  focusContent();
}

void ViewsWindow::focusAddress() {
  closeAside();
  focus_content_ = false;
  if ((fullscreen_ || page_fullscreen_) && !peek_chrome_) {
    peek_chrome_ = true;
    updateFullscreenChrome();
  }
  chrome_asked_.start();
  if (top_ui_view_) top_ui_view_->RequestFocus();
  if (top_ui_) {
    // Hand over the state first so the address bar shows the current tab.
    top_ui_->ExecuteJavaScript(
        "window.thbState&&thbState(" +
        QString::fromUtf8(QJsonDocument(stateJson(false))
                              .toJson(QJsonDocument::Compact)) +
        ");window.thbFocusAddress&&thbFocusAddress()");
  }
}

void ViewsWindow::openFind() {
  BrowserTab* tab = tabs_->activeTab();
  if (!tab || !tab->browser() || !top_ui_view_) return;
  closeAside();
  find_open_ = true;
  focus_content_ = false;
  if ((fullscreen_ || page_fullscreen_) && !peek_chrome_) {
    peek_chrome_ = true;
    updateFullscreenChrome();
  }
  setChromeRowHeight();
  top_ui_view_->RequestFocus();
  top_ui_->ExecuteJavaScript("window.thbOpenFind&&thbOpenFind()");
}

void ViewsWindow::closeFind() {
  if (!find_open_) return;
  find_open_ = false;
  tabs_->stopFind();
  // Ending a search clears the page's selection and with it the caret of the
  // field the user was in, which then looks focused but ignores typing.
  BrowserTab* tab = tabs_->activeTab();
  if (tab && tab->browser() && tab->browser()->GetMainFrame()) {
    tab->browser()->GetMainFrame()->ExecuteJavaScript(R"JS((() => {
      const restore = () => {
        const field = document.activeElement;
        if (!field || field.selectionStart == null) return;
        field.setSelectionRange(field.selectionStart, field.selectionEnd);
      };
      restore();
      setTimeout(restore, 30);
    })())JS", CefString(), 0);
  }
  if (top_ui_) {
    top_ui_->ExecuteJavaScript("window.thbCloseFind&&thbCloseFind()");
  }
  setChromeRowHeight();
}

void ViewsWindow::setChromeRowHeight() {
  if (!top_ui_ || !top_ui_view_) return;
  top_ui_->setFindBarVisible(find_open_);
  top_ui_->setFavoritesBarVisible(
      UserData::instance()->settings().favorites_bar);
  top_ui_view_->InvalidateLayout();
  if (right_column_) right_column_->InvalidateLayout();
  if (window_) window_->Layout();
}

void ViewsWindow::setFullscreen(bool fullscreen) {
  if (!window_ || fullscreen_ == fullscreen) return;
  fullscreen_ = fullscreen;
  peek_chrome_ = false;
  window_->SetFullscreen(fullscreen_ || page_fullscreen_);
  updateFullscreenChrome();
  notifyUi();
}

void ViewsWindow::updateFullscreenChrome() {
  const bool visible = !(fullscreen_ || page_fullscreen_) || peek_chrome_;
  if (top_ui_view_) top_ui_view_->SetVisible(visible);
  if (sidebar_ui_view_) sidebar_ui_view_->SetVisible(visible);
  updateFrame();
  if (window_) window_->Layout();
}

void ViewsWindow::updateFrame() {
  if (!window_ || !root_layout_) return;
  // Browser views swallow mouse events, so the resize border needs its own
  // strip around them. Maximized and fullscreen windows reach the edges.
  const int frame = fullscreen_ || page_fullscreen_ || window_->IsMaximized() ||
                            window_->IsFullscreen()
                        ? 0
                        : kResizeBorder;
  if (frame == frame_) return;
  frame_ = frame;
  CefBoxLayoutSettings settings{};
  settings.horizontal = 1;
  settings.inside_border_insets = {frame, frame, frame, frame};
  root_layout_ = window_->SetToBoxLayout(settings);
  if (sidebar_ui_view_) root_layout_->SetFlexForView(sidebar_ui_view_, 0);
  root_layout_->SetFlexForView(right_column_, 1);
  window_->Layout();
  updateDragRegions();
}

void ViewsWindow::updateDragRegions() {
  if (!window_) return;
  std::vector<CefDraggableRegion> regions;
  // While a menu is open, clicks on the title bar have to reach the page so
  // that they can dismiss it.
  if (overlay_type_.isEmpty() || overlay_passive_) {
    const auto collect = [&](const CefRefPtr<ChromeUiView>& ui,
                             const CefRefPtr<CefBrowserView>& view) {
      if (!ui || !view || !view->IsVisible()) return;
      CefPoint origin(0, 0);
      view->ConvertPointToWindow(origin);
      for (CefDraggableRegion region : ui->draggableRegions()) {
        region.bounds.x += origin.x;
        region.bounds.y += origin.y;
        regions.push_back(region);
      }
    };
    collect(top_ui_, top_ui_view_);
    collect(sidebar_ui_, sidebar_ui_view_);
  }
  window_->SetDraggableRegions(regions);
}

void ViewsWindow::notifyUi() {
  if (notify_queued_ || shutting_down_) return;
  notify_queued_ = true;
  QMetaObject::invokeMethod(
      this,
      [this]() {
        notify_queued_ = false;
        if (shutting_down_) return;
        const auto push = [this](const CefRefPtr<ChromeUiView>& ui, bool full) {
          if (!ui) return;
          QJsonObject state = stateJson(full);
          state["page"] = pageToolsJson();
          ui->ExecuteJavaScript(
              "window.thbState&&thbState(" +
              QString::fromUtf8(
                  QJsonDocument(state).toJson(QJsonDocument::Compact)) +
              ")");
        };
        push(top_ui_, false);
        push(sidebar_ui_, false);
        push(aside_ui_, false);
        if (!overlay_type_.isEmpty() && !isSuggest(overlay_type_)) {
          push(overlay_ui_, true);
        }
      },
      Qt::QueuedConnection);
}

void ViewsWindow::copyText(const QString& text, bool secret) {
  // Qt GUI is not linked, so the clipboard is reached through a chrome page.
  if (!top_ui_) return;
  top_ui_->CopyText(text);
  if (!secret) return;
  QTimer::singleShot(30000, QCoreApplication::instance(), [text]() {
    // This window may be gone by then.
    for (ViewsWindow* window : std::as_const(g_windows)) {
      if (window->shutting_down_ || !window->top_ui_) continue;
      window->top_ui_->ForgetCopy(text);
      return;
    }
  });
}

// The picture as it is on the page. CEF can fetch it, but only a page can put it
// on the clipboard.
void ViewsWindow::copyImage(int tab_id, const QString& url) {
  class Fetched : public CefDownloadImageCallback {
   public:
    explicit Fetched(CefRefPtr<ChromeUiView> ui) : ui_(ui) {}
    void OnDownloadImageFinished(const CefString& image_url, int status,
                                 CefRefPtr<CefImage> image) override {
      int width = 0;
      int height = 0;
      CefRefPtr<CefBinaryValue> png =
          image && !image->IsEmpty()
              ? image->GetAsPNG(1.0f, true, width, height)
              : nullptr;
      if (!png || png->GetSize() == 0) return;
      QByteArray bytes(static_cast<qsizetype>(png->GetSize()),
                       Qt::Uninitialized);
      png->GetData(bytes.data(), bytes.size(), 0);
      ui_->CopyImage(bytes);
    }

   private:
    const CefRefPtr<ChromeUiView> ui_;
    IMPLEMENT_REFCOUNTING(Fetched);
  };
  BrowserTab* tab = tabs_->tabById(tab_id);
  if (!tab || !tab->browser() || !top_ui_) return;
  tab->browser()->GetHost()->DownloadImage(url.toStdString(), false, 0, false,
                                           new Fetched(top_ui_));
}

void ViewsWindow::showLink(int tab_id, const QString& url) {
  BrowserTab* front = frontTab();
  if (!window_ || shutting_down_ || !content_ || !front ||
      front->id() != tab_id) {
    return;
  }
  if (page_fullscreen_) {
    link_address_.hide();
    return;
  }
  CefPoint origin(0, 0);
  content_->ConvertPointToWindow(origin);
  const CefSize size = content_->GetSize();
  CefRect page(origin.x, origin.y, size.width, size.height);
  if (aside_open_) {
    const int inset = 1 + kAsidePadding;
    page = CefRect(origin.x + aside_frame_.x + inset, origin.y + aside_frame_.y,
                   aside_frame_.width - 2 * inset, aside_frame_.height - inset);
  }
  link_address_.show(window_, page, url, tabs_->isPrivate() || ChromeIsDark());
}

void ViewsWindow::openFile() {
  chooseFile(FILE_DIALOG_OPEN, QStringLiteral("파일 열기"), QString(), QString(),
             [self = QPointer(this)](const QString& path) {
               if (!self) return;
               self->tabs_->navigate(QUrl::fromLocalFile(path).toString());
               self->focusContent();
             });
}

void ViewsWindow::savePage(PageFile kind) {
  BrowserTab* tab = tabs_->activeTab();
  if (!tab || !tab->browser() || isInternalUiUrl(tab->url())) return;
  const auto save = [self = QPointer(this), id = tab->id(),
                     kind](const QString& path) {
    BrowserTab* tab = self ? self->tabs_->tabById(id) : nullptr;
    if (!tab) return;
    const bool picture =
        kind == PageFile::kPicture || kind == PageFile::kLongPicture;
    SavePageFile(tab, kind, path,
                 picture ? [self](const QByteArray& png) {
                   if (self && self->top_ui_) self->top_ui_->CopyImage(png);
                 } : std::function<void(const QByteArray&)>());
  };
  const auto save_as_asked = [self = QPointer(this), kind, save](
                                 const QString& path) {
    if (!self) return;
    if (!UserData::instance()->settings().ask_download) {
      save(path);
      return;
    }
    const QString suffix = QLatin1String(SuffixOf(kind));
    self->chooseFile(FILE_DIALOG_SAVE, QStringLiteral("저장할 위치"), path,
                     suffix, [save, suffix](const QString& chosen) {
                       save(chosen.endsWith(suffix, Qt::CaseInsensitive)
                                ? chosen
                                : chosen + suffix);
                     });
  };
  const QString path = FreePathFor(tab, kind);
  if (kind != PageFile::kPage) {
    save_as_asked(path);
    return;
  }
  // A picture or a PDF is a file already.
  CefRefPtr<CefDictionaryValue> question = CefDictionaryValue::Create();
  question->SetString("expression", "document.contentType");
  AskEngine(tab->browser(), "Runtime.evaluate", question,
            [browser = tab->browser(), url = tab->url(), path,
             save_as_asked](const std::optional<QJsonObject>& answer) {
              const QString type = answer ? answer->value("result")
                                                .toObject()
                                                .value("value")
                                                .toString()
                                          : QString();
              if (type.isEmpty() || type.contains("html")) {
                save_as_asked(path);
              } else {
                browser->GetHost()->StartDownload(url.toStdString());
              }
            });
}

void ViewsWindow::favoriteAll() {
  UserData* data = UserData::instance();
  QList<BrowserTab*> pages;
  for (BrowserTab* tab : tabs_->tabList()) {
    if (!tab->isAside() && UserData::canBeFavorite(tab->url())) {
      pages.append(tab);
    }
  }
  if (pages.isEmpty()) return;
  const int folder = data->addFolder(
      QStringLiteral("탭 %1개 (%2)")
          .arg(pages.size())
          .arg(QDate::currentDate().toString(QStringLiteral("M월 d일"))));
  for (const BrowserTab* tab : std::as_const(pages)) {
    data->addFavorite(tab->url(), tab->title(), tab->faviconUrl(), folder);
  }
  showOverlay("favedit", QJsonObject{{"id", folder}, {"added", true}});
}

QStringList ViewsWindow::droppedUrls(const QJsonObject& params) const {
  QStringList urls;
  if (paramBool(params, "files")) {
    for (const QString& path : ChromeUiView::draggedFiles()) {
      urls.append(QUrl::fromLocalFile(path).toString());
    }
    return urls;
  }
  // From any page: it only gets to say where on the web to go, or what to
  // search for.
  const QString text = paramString(params, "text").trimmed().left(8192);
  if (text.isEmpty()) return urls;
  const QString engine = UserData::instance()->settings().search_engine;
  const QString url = ResolveAddressInput(text, engine);
  const QString scheme = QUrl(url).scheme();
  urls.append(scheme == "http" || scheme == "https"
                  ? url
                  : SearchUrl(text.simplified().left(500), engine));
  return urls;
}

QJsonObject ViewsWindow::drop(const QJsonObject& params) {
  const QStringList urls = droppedUrls(params);
  if (urls.isEmpty()) return errorReply("nothing was dropped");
  const bool files = paramBool(params, "files");
  const QString onto = paramString(params, "onto");
  if (onto == "favorites") {
    UserData* data = UserData::instance();
    for (const QString& url : urls) {
      const int id = data->addFavorite(
          url, files ? QUrl(url).fileName() : paramString(params, "title"),
          QString(), paramInt(params, "parent", 0));
      data->moveFavorite(id, paramInt(params, "parent", 0),
                         paramInt(params, "before", 0));
    }
  } else if (onto == "tab" || onto == "page") {
    BrowserTab* tab = onto == "tab" ? tabs_->tabById(paramInt(params, "id"))
                                    : tabs_->activeTab();
    if (!tab) return errorReply("no such tab");
    tab->loadUrl(urls.first());
    tabs_->setActiveById(tab->id());
    focusContent();
  } else {
    int index = paramInt(params, "index", tabs_->stripCount());
    focus_content_ = true;
    for (const QString& url : urls) {
      tabs_->createTab(url);
      tabs_->moveTabById(tabs_->activeTabId(), index++);
    }
  }
  QJsonObject reply;
  reply["ok"] = true;
  return reply;
}

// Let go of over the tabs of another window, a tab goes there.
bool ViewsWindow::dropTabElsewhere(int tab_id, const CefPoint& at) {
  const auto inside = [&at](const CefRect& r) {
    return at.x >= r.x && at.x < r.x + r.width && at.y >= r.y &&
           at.y < r.y + r.height;
  };
  if (window_ && inside(window_->GetBounds())) return false;
  for (ViewsWindow* other : std::as_const(g_windows)) {
    if (other == this || !other->window_ || other->shutting_down_ ||
        other->window_->IsMinimized() ||
        other->tabs_->isPrivate() != tabs_->isPrivate()) {
      continue;
    }
    CefRect strip = other->window_->GetBounds();
    if (other->tabs_on_left_) {
      strip.width = 224;
    } else {
      strip.height = kTabStripHeight + 20;
    }
    const CefRefPtr<ChromeUiView>& ui =
        other->tabs_on_left_ ? other->sidebar_ui_ : other->top_ui_;
    if (!inside(strip) || !ui) continue;
    // Only the page knows between which tabs that is. It asks for the tab.
    ui->ExecuteJavaScript(QStringLiteral("window.thbTakeTab&&thbTakeTab(%1,%2)")
                              .arg(tab_id)
                              .arg(other->tabs_on_left_ ? at.y - strip.y
                                                        : at.x - strip.x));
    return true;
  }
  return false;
}

void ViewsWindow::buildUi() {
  updateTitle();
  // Root is always a horizontal box: [optional vertical-tabs sidebar] +
  // right column. The right column is always vertical: [chrome toolbar/top] +
  // browser content. Content is never reparented when the layout changes.
  CefBoxLayoutSettings root_settings{};
  root_settings.horizontal = 1;
  root_settings.between_child_spacing = 0;
  root_settings.inside_border_horizontal_spacing = 0;
  root_settings.inside_border_vertical_spacing = 0;
  root_layout_ = window_->SetToBoxLayout(root_settings);

  right_column_ = CefPanel::CreatePanel(nullptr);
  CefBoxLayoutSettings right_settings{};
  right_settings.horizontal = 0;
  right_settings.between_child_spacing = 0;
  right_settings.inside_border_horizontal_spacing = 0;
  right_settings.inside_border_vertical_spacing = 0;
  right_layout_ = right_column_->SetToBoxLayout(right_settings);

  content_ = CefPanel::CreatePanel(new LayoutWatcher([self = QPointer(this)]() {
    if (self && !self->shutting_down_) self->placeAside();
  }));
  content_->SetToFillLayout();
  aside_layer_ = CefPanel::CreatePanel(nullptr);
  aside_layer_->SetToFillLayout();
  aside_slot_ = CefPanel::CreatePanel(nullptr);
  aside_pages_ = CefPanel::CreatePanel(nullptr);
  aside_pages_->SetToFillLayout();
  aside_slot_->AddChildView(aside_pages_);
  aside_layer_->AddChildView(aside_slot_);
  content_->AddChildView(aside_layer_);
  right_column_->AddChildView(content_);
  right_layout_->SetFlexForView(content_, 1);

  window_->AddChildView(right_column_);
  root_layout_->SetFlexForView(right_column_, 1);

  updateColors();
  applyLayout();
}

void ViewsWindow::OnThemeChanged(CefRefPtr<CefView> view) {
  // CEF has just gone back to its own colours, for the panels as well.
  QMetaObject::invokeMethod(this, &ViewsWindow::updateColors,
                            Qt::QueuedConnection);
}

void ViewsWindow::updateColors() {
  if (!window_ || !right_column_) return;
  const bool dark = tabs_->isPrivate() || ChromeIsDark();
  window_->SetBackgroundColor(ChromeStripColor(dark));
  right_column_->SetBackgroundColor(ChromeSurfaceColor(dark));
  content_->SetBackgroundColor(ChromeSurfaceColor(ChromeIsDark()));
}

void ViewsWindow::scheduleApplyLayout() {
  if (apply_layout_queued_) return;
  apply_layout_queued_ = true;
  QMetaObject::invokeMethod(
      this,
      [this]() {
        apply_layout_queued_ = false;
        applyLayout();
      },
      Qt::QueuedConnection);
}

void ViewsWindow::closeChromeView(CefRefPtr<ChromeUiView>& ui,
                                  CefRefPtr<CefBrowserView>& view) {
  if (view) DestroyBrowserView(view);
  ui = nullptr;
  view = nullptr;
}

void ViewsWindow::applyLayout() {
  if (!window_ || !right_column_) return;
  closeOverlay();
  closeAside();
  tabs_on_left_ = AllTabs::instance()->tabsPosition() == "left";
  const ChromePart desired =
      tabs_on_left_ ? ChromePart::kToolbar : ChromePart::kTop;

  if (top_ui_view_ && (!has_top_part_ || top_part_ != desired)) {
    closeChromeView(top_ui_, top_ui_view_);
    has_top_part_ = false;
  }
  if (!top_ui_view_) {
    top_ui_ = new ChromeUiView(desired, tabs_->isPrivate());
    top_ui_->setFindBarVisible(find_open_);
    top_ui_->setFavoritesBarVisible(
        UserData::instance()->settings().favorites_bar);
    top_ui_->setDragRegionsChanged([this]() { updateDragRegions(); });
    top_ui_->setEscape([this]() {
      // Not left to the page: what is typed next would still end up there.
      if (!find_open_) return false;
      closeFind();
      focusContent();
      return true;
    });
    top_ui_->setRecovered([this]() {
      notifyUi();
      refocus();
    });
    top_ui_view_ = top_ui_->Create();
    top_part_ = desired;
    has_top_part_ = true;
    right_column_->AddChildViewAt(top_ui_view_, 0);
    right_layout_->SetFlexForView(top_ui_view_, 0);
    right_layout_->SetFlexForView(content_, 1);
  }

  if (tabs_on_left_) {
    if (!sidebar_ui_view_) {
      sidebar_ui_ =
          new ChromeUiView(ChromePart::kSidebar, tabs_->isPrivate());
      sidebar_ui_->setDragRegionsChanged([this]() { updateDragRegions(); });
      sidebar_ui_view_ = sidebar_ui_->Create();
      window_->AddChildViewAt(sidebar_ui_view_, 0);
      root_layout_->SetFlexForView(sidebar_ui_view_, 0);
    }
    root_layout_->SetFlexForView(right_column_, 1);
  } else {
    if (sidebar_ui_view_) {
      closeChromeView(sidebar_ui_, sidebar_ui_view_);
    }
    root_layout_->SetFlexForView(right_column_, 1);
  }
  updateFullscreenChrome();
  window_->InvalidateLayout();
  notifyUi();
}

void ViewsWindow::scheduleUpdateContent() {
  if (update_content_queued_) return;
  update_content_queued_ = true;
  QMetaObject::invokeMethod(
      this,
      [this]() {
        update_content_queued_ = false;
        updateContent();
      },
      Qt::QueuedConnection);
}

void ViewsWindow::hideInactiveTabs() {
  if (!content_) return;
  for (BrowserTab* tab : tabs_->tabList()) {
    // Agent tabs stay visible underneath the active one: a hidden view drops
    // mouse input and stops producing frames.
    if (tab->browserView() && !tab->isActive()) {
      tab->browserView()->SetVisible(tab->isAside());
    }
  }
}

void ViewsWindow::updateContent() {
  if (!content_) return;
  BrowserTabs* tabs = tabs_;
  const QList<BrowserTab*>& list = tabs->tabList();

  BrowserTab* active = tabs->activeTab();
  CefRefPtr<CefView> active_view =
      active ? CefRefPtr<CefView>(active->browserView()) : nullptr;
  const bool switched =
      active_view && !(shown_view_ && shown_view_->IsSame(active_view));
  if (switched) closeAside();

  // Keep every live tab's browser view attached and toggle visibility so a
  // closing/tab-switching background view keeps its CEF lifecycle intact.
  QList<CefRefPtr<CefView>> live;
  for (BrowserTab* tab : list) {
    CefRefPtr<CefBrowserView> view = tab->browserView();
    if (!view) continue;
    live.append(view);
    bool present = false;
    for (const CefRefPtr<CefView>& existing : content_views_) {
      if (existing->IsSame(view)) {
        present = true;
        break;
      }
    }
    if (!present) {
      if (tab->isAside()) {
        ensureAsideUi();
        aside_pages_->AddChildViewAt(view, 0);
      } else {
        // Underneath the others: reordering the active view would blur it.
        content_->AddChildViewAt(view, 0);
      }
      content_views_.append(view);
      if (tab == tabs->asideTab()) showSelectedAside();
    }
    if (tab->isActive()) view->SetVisible(true);
  }
  if (switched) {
    content_->ReorderChildView(active_view, -1);
    // An empty tab is there to be given an address; in others typing goes on.
    const bool was_content = focus_content_;
    focus_content_ = active->openerId() != 0 ||
                     (active->url() != kNewTabUrl &&
                      active->url() != "about:blank");
    if (focus_content_) {
      focusContent();
    } else if (was_content) {
      focusAddress();
    }
    // Focus has to be gone before the old page is hidden. Otherwise hiding it
    // hands focus on as the Tab key would, which selects the text in the new
    // page's field, and the next key replaces it. CEF moves focus in a task of
    // its own, so this one has to queue up behind it.
    CefPostTask(TID_UI, base::BindOnce(
                            [](QPointer<ViewsWindow> self) {
                              if (self) self->hideInactiveTabs();
                            },
                            QPointer<ViewsWindow>(this)));
  } else {
    hideInactiveTabs();
  }

  for (int i = content_views_.size() - 1; i >= 0; --i) {
    const CefRefPtr<CefView>& existing = content_views_.at(i);
    bool stillLive = false;
    for (const CefRefPtr<CefView>& v : live) {
      if (v->IsSame(existing)) {
        stillLive = true;
        break;
      }
    }
    if (!stillLive) {
      if (CefRefPtr<CefView> parent = existing->GetParentView()) {
        parent->AsPanel()->RemoveChildView(existing);
      }
      content_views_.removeAt(i);
    }
  }
  shown_view_ = active_view;
  if (switched) {
    if (find_open_) closeFind();
    syncPrompt();
  }
  if (overlay_type_.isEmpty()) ensureOverlay();
}

// ------------------------------------------------------ the agents' panel

BrowserTab* ViewsWindow::frontTab() const {
  return aside_open_ ? tabs_->asideTab() : tabs_->activeTab();
}

void ViewsWindow::ensureAsideUi() {
  if (aside_ui_ || !aside_layer_ || shutting_down_) return;
  aside_ui_ =
      new ChromeUiView(ChromePart::kTop, false, "thb://chrome/agents.html");
  aside_ui_->setGotFocus([this]() {
    if (aside_open_ && !overlay_type_.isEmpty() && overlay_type_ != "prompt") {
      closeOverlay();
    }
  });
  aside_ui_view_ = aside_ui_->Create();
  aside_layer_->AddChildViewAt(aside_ui_view_, 0);
}

void ViewsWindow::placeAside() {
  if (!content_ || !aside_slot_) return;
  const CefSize area = content_->GetSize();
  if (area.width < 1 || area.height < 1) return;
  // Under the toolbar like other panels. What it leaves free at the side shows
  // that the user's own page is still there.
  const int edge = 8;
  const int sides = 2 * (1 + kAsidePadding);
  const int left = std::clamp(area.width - kAsidePage - sides - edge, edge,
                              std::max(edge, area.width * 12 / 100));
  const CefRect frame(left, 2, std::max(200, area.width - left - edge),
                      std::max(200, area.height - 2 - 12));
  if (frame == aside_frame_) return;
  aside_frame_ = frame;
  const int inset = 1 + kAsidePadding;
  CefBoxLayoutSettings settings{};
  settings.horizontal = 0;
  settings.inside_border_insets.top = frame.y + 1 + kAsideHeader;
  settings.inside_border_insets.left = frame.x + inset;
  settings.inside_border_insets.bottom =
      std::max(0, area.height - frame.y - frame.height) + inset;
  settings.inside_border_insets.right = edge + inset;
  aside_slot_->SetToBoxLayout(settings)->SetFlexForView(aside_pages_, 1);
  content_->InvalidateLayout();
  notifyUi();
}

void ViewsWindow::showSelectedAside() {
  BrowserTab* selected = tabs_->asideTab();
  for (BrowserTab* tab : tabs_->tabList()) {
    tab->setAsideShown(aside_open_ && tab == selected);
  }
  if (!selected || !selected->browserView() || !aside_pages_) return;
  CefRefPtr<CefView> parent = selected->browserView()->GetParentView();
  if (parent && parent->IsSame(aside_pages_)) {
    aside_pages_->ReorderChildView(selected->browserView(), -1);
  }
}

void ViewsWindow::openAside() {
  if (aside_open_ || !content_ || shutting_down_ || page_fullscreen_ ||
      tabs_->isPrivate()) {
    return;
  }
  closeOverlay();
  ensureAsideUi();
  aside_open_ = true;
  showSelectedAside();
  // Until the page is there it would only be a white area.
  if (aside_ready_) content_->ReorderChildView(aside_layer_, -1);
  aside_ui_view_->RequestFocus();
  if (top_ui_) top_ui_->ExecuteJavaScript("window.thbBlur&&thbBlur()");
  syncPrompt();
  notifyUi();
}

void ViewsWindow::closeAside(bool keep_focus) {
  if (!aside_open_) return;
  if (!overlay_type_.isEmpty()) closeOverlay();
  aside_open_ = false;
  showSelectedAside();
  if (!content_) return;
  aside_ui_->ExecuteJavaScript("window.thbBlur&&thbBlur()");
  if (!keep_focus) returnFocus();
  content_->ReorderChildView(aside_layer_, 0);
  syncPrompt();
  notifyUi();
}

void ViewsWindow::toggleAside() {
  if (aside_open_) {
    closeAside();
    return;
  }
  // All agents work in one window.
  for (ViewsWindow* other : std::as_const(g_windows)) {
    if (tabs_->asideTab() || !other->tabs_->asideTab() || !other->window_) {
      continue;
    }
    if (other->window_->IsMinimized()) other->window_->Restore();
    other->window_->Activate();
    other->window_->BringToTop();
    other->toggleAside();
    return;
  }
  // The one that waits for the user comes first.
  for (const AgentSession& session : AllTabs::instance()->agentSessions()) {
    if (session.state != "handed" || session.tab_ids.isEmpty()) continue;
    if (!session.tab_ids.contains(tabs_->asideTab() ? tabs_->asideTab()->id()
                                                    : 0)) {
      tabs_->selectAside(session.tab_ids.first());
    }
    break;
  }
  openAside();
}

// Keys that mean the page in the panel while it is open. What concerns the
// user's own tabs closes the panel, and what does not work in it does nothing.
bool ViewsWindow::runAsideShortcut(const QString& name) {
  BrowserTab* tab = tabs_->asideTab();
  CefRefPtr<CefBrowser> browser = tab ? tab->browser() : nullptr;
  if (name == "nextTab" || name == "previousTab") {
    tabs_->selectAsideRelative(name == "nextTab" ? 1 : -1);
  } else if (name == "focusAddress") {
    aside_ui_view_->RequestFocus();
    aside_ui_->ExecuteJavaScript("window.thbFocusAddress&&thbFocusAddress()");
  } else if (name == "closeTab") {
    if (tab) tabs_->closeTabById(tab->id());
  } else if (name == "reload" || name == "hardReload") {
    if (tab) tabs_->reloadTab(tab->id(), name == "hardReload");
  } else if (name == "back") {
    if (browser && browser->CanGoBack()) browser->GoBack();
  } else if (name == "forward") {
    if (browser && browser->CanGoForward()) browser->GoForward();
  } else if (name == "mute") {
    if (tab) tab->setMuted(!tab->muted());
  } else if (name == "devTools") {
    if (tab) tab->toggleDevTools();
  } else {
    return name.startsWith("find") || name.startsWith("zoom") ||
           name == "print" || name == "favorite" || name == "viewSource" ||
           name == "fillLogin";
  }
  return true;
}

QJsonObject ViewsWindow::asideJson() const {
  QJsonArray list;
  for (BrowserTab* tab : tabs_->tabList()) {
    if (!tab->isAside()) continue;
    QJsonObject t;
    t["id"] = tab->id();
    t["title"] = shownTitle(tab);
    t["url"] = tab->url();
    t["favicon"] = tab->faviconUrl();
    t["loading"] = tab->loading();
    t["audible"] = tab->audible();
    t["muted"] = tab->muted();
    t["agent"] = tab->isAgent();
    list.append(t);
  }
  BrowserTab* tab = tabs_->asideTab();
  QJsonObject aside;
  aside["open"] = aside_open_;
  aside["tabs"] = list;
  aside["id"] = tab ? tab->id() : 0;
  aside["canGoBack"] = tab && tab->browser() && tab->browser()->CanGoBack();
  aside["canGoForward"] =
      tab && tab->browser() && tab->browser()->CanGoForward();
  aside["elsewhere"] =
      !tab && std::any_of(g_windows.begin(), g_windows.end(),
                          [](const ViewsWindow* window) {
                            return window->tabs_->asideTab() != nullptr;
                          });
  aside["x"] = aside_frame_.x;
  aside["y"] = aside_frame_.y;
  aside["width"] = aside_frame_.width;
  aside["height"] = aside_frame_.height;
  return aside;
}

QJsonObject ViewsWindow::asideAction(const QString& op,
                                     const QJsonObject& params) {
  BrowserTab* tab = tabs_->asideTab();
  QJsonObject reply;
  reply["ok"] = true;
  if (op == "aside") {
    if (!params.contains("open")) {
      toggleAside();
    } else if (paramBool(params, "open")) {
      openAside();
    } else {
      closeAside(paramBool(params, "keepFocus"));
    }
  } else if (op == "asideReady") {
    aside_ready_ = true;
    if (aside_ui_) aside_ui_->MakeTransparent();
    if (aside_open_) content_->ReorderChildView(aside_layer_, -1);
    notifyUi();
  } else if (op == "asideSelect") {
    tabs_->selectAside(paramInt(params, "id"));
  } else if (!tab) {
    return errorReply("no such tab");
  } else if (op == "asideNavigate") {
    const QString raw = paramString(params, "url").trimmed();
    if (raw.isEmpty()) return errorReply("empty url");
    tab->loadUrl(ResolveAddressInput(
        raw, UserData::instance()->settings().search_engine));
    focusContent();
  } else if (op == "asideGo") {
    const QString where = paramString(params, "where");
    if (where == "stop") {
      if (tab->browser()) tab->browser()->StopLoad();
    } else {
      runAsideShortcut(where);
    }
  } else if (op == "asideBring") {
    // A page an agent works with stays with it; the user gets another one.
    if (tab->isAgent()) {
      focus_content_ = true;
      tabs_->createTab(tab->url());
    } else {
      tabs_->bringBack(tab->id());
    }
  } else {
    return errorReply("unknown op");
  }
  return reply;
}

void ViewsWindow::editFavorite() {
  BrowserTab* tab = tabs_->activeTab();
  if (!tab || !UserData::canBeFavorite(tab->url())) return;
  UserData* data = UserData::instance();
  const Favorite* known = data->favoriteByUrl(tab->url());
  QJsonObject params;
  params["added"] = !known;
  params["id"] = known ? known->id
                       : data->addFavorite(tab->url(), tab->title(),
                                           tab->faviconUrl());
  showOverlay("favedit", params);
}

void ViewsWindow::openFavorite(int id, const QString& where) {
  const UserData* data = UserData::instance();
  const Favorite* item = data->favoriteById(id);
  if (!item) return;
  QStringList urls;
  if (item->folder) {
    for (const Favorite& child : data->favorites()) {
      if (child.parent == id && !child.folder) urls.append(child.url);
    }
  } else {
    urls.append(item->url);
  }
  if (urls.isEmpty()) return;
  if (openElsewhere(urls, where.isEmpty() && item->folder ? "tab" : where)) {
    return;
  }
  tabs_->navigate(urls.first());
  focusContent();
}

bool ViewsWindow::openElsewhere(const QStringList& urls, const QString& where) {
  if (where == "window" || where == "private") {
    WindowOptions options;
    options.is_private = where == "private" || tabs_->isPrivate();
    options.urls = urls;
    open(options);
  } else if (where == "tab") {
    TabOptions options;
    options.activate = false;
    options.opener_id = tabs_->activeTabId();
    for (const QString& url : urls) tabs_->openTab(url, options);
  } else {
    return false;
  }
  return true;
}

namespace {

QJsonObject ImportFavorites(const QList<Favorite>& items) {
  UserData* data = UserData::instance();
  QJsonObject result;
  result["favorites"] = data->importFavorites(items, 0);
  if (!items.isEmpty() && !data->settings().favorites_bar) {
    data->setSetting("favoritesBar", "1");
  }
  return result;
}

QJsonObject ImportLogins(const QList<NewLogin>& logins) {
  QJsonObject result;
  const std::optional<int> saved = Vault::instance()->saveAll(logins);
  if (saved) {
    result["passwords"] = *saved;
  } else {
    result["passwordsFailed"] = true;
  }
  result["passwordsOpenly"] = static_cast<int>(
      std::count_if(logins.begin(), logins.end(), [](const NewLogin& login) {
        return !Vault::accepts(login.origin);
      }));
  return result;
}

}  // namespace

QJsonObject ViewsWindow::importFrom(const ImportSource& source,
                                    const QStringList& what) {
  const bool passwords = what.contains("passwords");
  if (passwords && Vault::instance()->state() != Vault::State::kOpen) {
    return errorReply("vault");
  }
  static bool busy = false;
  if (std::exchange(busy, true)) {
    return errorReply(QStringLiteral("아직 가져오는 중입니다"));
  }
  const bool history = what.contains("history");
  const bool logins = what.contains("logins");
  const int operation = StartOperation();
  auto result = std::make_shared<QJsonObject>();
  if (what.contains("favorites")) {
    *result = ImportFavorites(ReadChromiumBookmarks(source.id));
  }
  auto found = std::make_shared<Imported>();
  QThread* reader =
      QThread::create([found, source, history, passwords, logins]() {
        *found = ReadBrowser(source, history, passwords, logins);
      });
  QObject::connect(
      reader, &QThread::finished, qApp,
      [reader, found, result, operation, history, passwords, logins]() {
        reader->deleteLater();
        const auto add = [&result](const QJsonObject& more) {
          for (auto it = more.begin(); it != more.end(); ++it) {
            result->insert(it.key(), it.value());
          }
        };
        if (history) {
          add({{"history", UserData::instance()->importHistory(found->visits)}});
        }
        if (passwords) {
          add(ImportLogins(found->logins));
          add({{"passwordsLocked", found->locked_logins}});
        }
        if (found->in_use) add({{"inUse", true}});
        const auto finish = [result, operation]() {
          busy = false;
          result->insert("ok", true);
          result->insert("done", true);
          result->insert("success", true);
          g_operations.insert(operation, *result);
        };
        if (!logins) {
          finish();
          return;
        }
        add({{"loginsLocked", found->locked_cookies}});
        KeepCookies(found->cookies, [result, finish](int sites) {
          result->insert("logins", sites);
          finish();
        });
      });
  reader->start();
  QJsonObject reply;
  reply["ok"] = true;
  reply["operation"] = operation;
  return reply;
}

void ViewsWindow::importFile(bool passwords) {
  chooseFile(
      FILE_DIALOG_OPEN,
      passwords ? QStringLiteral("비밀번호 파일 가져오기")
                : QStringLiteral("즐겨찾기 파일 가져오기"),
      QString(), passwords ? ".csv" : ".html",
      [self = QPointer<ViewsWindow>(this), passwords](const QString& path) {
        if (!self) return;
        QJsonObject result;
        if (passwords) {
          QFile file(path);
          const QList<NewLogin> logins =
              file.size() < 16 * 1024 * 1024 && file.open(QIODevice::ReadOnly)
                  ? ReadPasswordsCsv(file.readAll())
                  : QList<NewLogin>();
          if (logins.isEmpty()) {
            result["error"] = QStringLiteral("이 파일에는 비밀번호가 없습니다");
          } else {
            result = ImportLogins(logins);
            result["file"] = true;
          }
        } else {
          const QList<Favorite> items = ReadBookmarksHtml(path);
          if (items.isEmpty()) {
            result["error"] = QStringLiteral("이 파일에는 즐겨찾기가 없습니다");
          } else {
            result = ImportFavorites(items);
          }
        }
        BrowserTab* tab = self->tabs_->activeTab();
        if (!tab || !tab->browser() || !tab->url().startsWith(kSettingsUrl)) {
          return;
        }
        tab->browser()->GetMainFrame()->ExecuteJavaScript(
            "window.thbImported&&thbImported(" +
                QJsonDocument(result)
                    .toJson(QJsonDocument::Compact)
                    .toStdString() +
                ")",
            CefString(), 0);
      });
}

// ------------------------------------------------------------------- logins

void ViewsWindow::offerToSave(int tab_id) {
  BrowserTab* tab = tabs_->tabById(tab_id);
  if (!tab || !tab->madeLogin()) return;
  const MadeLogin& login = *tab->madeLogin();
  Vault* vault = Vault::instance();
  const bool open = vault->state() == Vault::State::kOpen;
  if (g_declined.contains(login.origin) ||
      (open && vault->never().contains(login.origin))) {
    tab->forgetMadeLogin();
    return;
  }
  if (open && vault->password(login.origin, login.user) == login.password) {
    tab->forgetMadeLogin();
    return;
  }
  notifyUi();
  if (tab_id == tabs_->activeTabId() &&
      (overlay_type_.isEmpty() || overlay_passive_)) {
    showOverlay("savelogin", QJsonObject(), true);
  }
}

// The saved logins below the field the user is in, like the list of the address
// bar: the page keeps the keyboard, and nothing is filled in until one is chosen.
void ViewsWindow::offerToFill(int tab_id, const QJsonObject& field) {
  const auto close = [this]() {
    if (overlay_type_ == "fill") closeOverlay();
  };
  if (field.isEmpty()) {
    // Pressing the mouse on the list takes the focus from the field as well.
    if (!overlay_focused_) close();
    return;
  }
  BrowserTab* tab = tabs_->tabById(tab_id);
  Vault* vault = Vault::instance();
  if (!tab || !tab->isActive() || tab->isAgent() || tab->driven() ||
      !window_ || !content_ || aside_open_ || !focus_content_ ||
      vault->state() == Vault::State::kNone ||
      (!overlay_type_.isEmpty() && overlay_type_ != "fill")) {
    return;
  }
  QJsonArray items;
  if (vault->state() == Vault::State::kLocked) {
    items.append(QJsonObject{{"locked", true}});
  }
  const QString typed = field["typed"].toString();
  for (const Login& login : vault->loginsFor(tab->loginOrigin())) {
    if (!login.user.startsWith(typed, Qt::CaseInsensitive)) continue;
    items.append(QJsonObject{{"user", login.user}});
    if (items.size() == 6) break;
  }
  if (items.isEmpty()) {
    close();
    return;
  }
  CefRefPtr<CefDisplay> display = window_->GetDisplay();
  const double scale = display ? display->GetDeviceScaleFactor() : 1;
  CefPoint origin(0, 0);
  content_->ConvertPointToWindow(origin);
  const CefSize size = content_->GetSize();
  // The page says where it is, so it is kept inside of the page.
  const auto at = [&field, scale](const char* key, int most) {
    return static_cast<int>(
        std::clamp(field[QLatin1String(key)].toDouble() / scale, 0.0,
                   static_cast<double>(std::max(0, most))));
  };
  const int frame = std::max(0, frame_);
  const int top = at("y", size.height - 40);
  fill_above_ = origin.y + top;
  QJsonObject shown;
  shown["items"] = items;
  shown["x"] = origin.x + at("x", size.width - 200) - frame;
  shown["y"] = origin.y + top + at("h", 80) + 2 - frame;
  shown["w"] = std::clamp(at("w", 420), 260, 420);
  if (overlay_type_ == "fill" && overlay_params_ == shown) return;
  chosen_offer_ = 0;
  showOverlay("fill", shown);
}

// The keys of that list, while the page has the keyboard.
bool ViewsWindow::takeFillKey(int key) {
  if (overlay_type_ != "fill" || !overlay_ui_) return false;
  const int count =
      static_cast<int>(overlay_params_["items"].toArray().size());
  if (key == 0x1B) {
    closeOverlay();
  } else if (key == 0x28 || key == 0x26) {
    chosen_offer_ = key == 0x28 ? chosen_offer_ % count + 1
                                : (chosen_offer_ + count) % (count + 1);
    if (chosen_offer_ == 0) chosen_offer_ = count;
    overlay_ui_->ExecuteJavaScript(
        QStringLiteral("window.thbSelect&&thbSelect(%1)")
            .arg(chosen_offer_ - 1));
  } else if (key == 0x0D && chosen_offer_ > 0) {
    takeFill(chosen_offer_ - 1);
  } else {
    return false;
  }
  return true;
}

void ViewsWindow::takeFill(int index) {
  if (overlay_type_ != "fill") return;
  const QJsonObject item =
      overlay_params_["items"].toArray().at(index).toObject();
  closeOverlay();
  if (item["locked"].toBool()) {
    showOverlay("logins", QJsonObject{{"fill", true}});
  } else if (!item.isEmpty()) {
    fillLogin(item["user"].toString());
  }
}

bool ViewsWindow::fillLogin(const QString& user) {
  BrowserTab* tab = tabs_->activeTab();
  if (!tab || tab->isAgent() || tab->driven()) return false;
  Vault* vault = Vault::instance();
  const std::optional<QString> password =
      vault->password(tab->loginOrigin(), user);
  if (!password) return false;
  tab->fillLogin(user, *password);
  if (!tabs_->isPrivate()) vault->noteUse(tab->loginOrigin(), user);
  return true;
}

void ViewsWindow::fillLoginShortcut() {
  BrowserTab* tab = tabs_->activeTab();
  if (!tab || tab->loginOrigin().isEmpty()) return;
  const QList<Login> logins = Vault::instance()->loginsFor(tab->loginOrigin());
  if (logins.size() == 1 && !tab->isAgent() && !tab->driven()) {
    fillLogin(logins.first().user);
    if (overlay_type_ == "logins") closeOverlay();
  } else {
    showOverlay("logins", QJsonObject());
  }
}

QJsonObject ViewsWindow::vaultAction(const QString& op,
                                     const QJsonObject& params) {
  Vault* vault = Vault::instance();
  BrowserTab* tab = tabs_->activeTab();
  const QString origin = paramString(params, "origin");
  const QString user = paramString(params, "user");
  QJsonObject reply;
  reply["ok"] = true;

  if (op == "vaultCreate" || op == "vaultUnlock" || op == "vaultChange") {
    if (vault->busy()) return errorReply("busy");
    const QString password = paramString(params, "password");
    if (op != "vaultUnlock") {
      const QString weakness = Vault::weakness(password);
      if (!weakness.isEmpty()) return errorReply(weakness);
    }
    const int operation = StartOperation();
    const Vault::Done done = [operation, op](bool ok) {
      FinishOperation(operation, ok,
                      ok                    ? QString()
                      : op == "vaultCreate" ? QStringLiteral("금고를 만들지 못했습니다")
                                            : QStringLiteral("금고 비밀번호가 맞지 않습니다"));
    };
    if (op == "vaultCreate") {
      vault->create(password, done);
    } else if (op == "vaultUnlock") {
      vault->unlock(password, done);
    } else {
      vault->changePassword(paramString(params, "old"), password, done);
    }
    reply["operation"] = operation;
  } else if (op == "vaultLock") {
    vault->lock();
  } else if (op == "vaultDestroy") {
    vault->destroy();
  } else if (op == "vaultLogins") {
    QJsonArray logins;
    for (const Login& login : vault->logins()) {
      QJsonObject o;
      o["origin"] = login.origin;
      o["user"] = login.user;
      o["used"] = static_cast<double>(login.used);
      logins.append(o);
    }
    reply["logins"] = logins;
    reply["never"] = QJsonArray::fromStringList(vault->never());
  } else if (op == "vaultPassword" || op == "vaultCopy") {
    // Someone at an unlocked browser must not get to read them all.
    if (!vault->justVerified()) {
      reply["verify"] = true;
      return reply;
    }
    const std::optional<QString> password = vault->password(origin, user);
    if (!password) return errorReply("no such login");
    if (op == "vaultCopy") {
      copyText(*password, true);
    } else {
      reply["password"] = *password;
    }
  } else if (op == "vaultRemove") {
    if (!vault->remove(origin, user)) {
      return errorReply(QStringLiteral("지우지 못했습니다"));
    }
  } else if (op == "vaultAskAgain") {
    vault->setNever(origin, false);
  } else if (op == "saveLogin") {
    if (!tab || !tab->madeLogin()) return errorReply("nothing to save");
    const MadeLogin login = *tab->madeLogin();
    if (!vault->save(login.origin, user, login.password)) {
      return errorReply(QStringLiteral("저장하지 못했습니다"));
    }
    tab->forgetMadeLogin();
  } else if (op == "declineLogin") {
    if (tab && tab->madeLogin()) {
      g_declined.insert(tab->madeLogin()->origin);
      if (paramBool(params, "never")) {
        vault->setNever(tab->madeLogin()->origin, true);
      }
      tab->forgetMadeLogin();
    }
  } else if (op == "fillLogin") {
    if (!fillLogin(user)) return errorReply("nothing to fill in");
  } else {
    return QJsonObject();
  }
  return reply;
}

QJsonObject ViewsWindow::clearData(const QJsonObject& params) {
  if (tabs_->isPrivate() || !top_ui_ || !top_ui_->browser()) {
    return errorReply(QStringLiteral("시크릿 창에서는 지울 기록이 없습니다"));
  }
  if (paramBool(params, "history")) {
    const int hours = paramInt(params, "hours", 0);
    UserData::instance()->clearHistory(
        hours > 0 ? QDateTime::currentMSecsSinceEpoch() - hours * 3600000LL
                  : 0);
  }
  const int operation = StartOperation();
  auto left = std::make_shared<int>(1);
  const auto done = [operation, left]() {
    if (--*left == 0) FinishOperation(operation, true);
  };
  CefRefPtr<CefBrowserHost> host = top_ui_->browser()->GetHost();
  if (paramBool(params, "cookies")) {
    ++*left;
    ClearSiteData(host, {}, done);
  }
  if (paramBool(params, "cache")) {
    ++*left;
    ClearCache(host, done);
  }
  done();
  QJsonObject reply;
  reply["ok"] = true;
  reply["operation"] = operation;
  return reply;
}

QJsonObject ViewsWindow::suggest(const QJsonObject& params) {
  const QString text = paramString(params, "text");
  const Settings& settings = UserData::instance()->settings();
  const QString engine = settings.search_engine;
  QJsonObject reply = SuggestAddresses(text, tabs_);
  reply["ok"] = true;
  searches_.cancel();
  chosen_offer_ = 0;
  const QJsonArray known = reply.value("items").toArray();
  if (known.isEmpty()) {
    if (overlay_type_ == "suggest") closeOverlay();
    return reply;
  }
  // The user has moved on to the page in the meantime.
  if (focus_content_) return reply;
  const auto show = [this, params](const QJsonArray& items) {
    QJsonObject shown = params;
    shown["items"] = items;
    if (overlay_type_ == "suggest") {
      overlay_params_ = shown;
      sendOverlayOpen();
    } else {
      showOverlay("suggest", shown);
    }
  };
  if (!settings.search_suggestions || tabs_->isPrivate() ||
      !SearchSuggestions::mayAsk(text)) {
    found_searches_.clear();
    show(known);
    return reply;
  }
  // Until the answer is there, what came for the letters before does. Else the
  // list would shrink and grow with every key.
  const QString typed = text.simplified();
  found_searches_.removeIf([&typed](const QString& word) {
    return !word.startsWith(typed, Qt::CaseInsensitive);
  });
  const QJsonArray items = WithSearches(known, text, found_searches_, engine);
  reply["items"] = items;
  show(items);
  searches_.ask(text, engine,
                [this, text, engine, known, show](const QStringList& found) {
                  found_searches_ = found;
                  // Nothing moves under a line that was chosen already.
                  if (overlay_type_ != "suggest" || chosen_offer_ || !top_ui_) {
                    return;
                  }
                  const QJsonArray items =
                      WithSearches(known, text, found, engine);
                  show(items);
                  top_ui_->ExecuteJavaScript(
                      "window.thbOffers&&thbOffers(" +
                      QString::fromUtf8(
                          QJsonDocument(QJsonObject{{"text", text},
                                                    {"items", items}})
                              .toJson(QJsonDocument::Compact)) +
                      ")");
                });
  return reply;
}

void ViewsWindow::chooseFile(cef_file_dialog_mode_t mode, const QString& title,
                             const QString& start, const QString& filter,
                             std::function<void(const QString&)> done) {
  class Chosen : public CefRunFileDialogCallback {
   public:
    explicit Chosen(std::function<void(const QString&)> done)
        : done_(std::move(done)) {}
    void OnFileDialogDismissed(
        const std::vector<CefString>& file_paths) override {
      if (!file_paths.empty()) {
        done_(QString::fromStdString(file_paths.front().ToString()));
      }
    }

   private:
    const std::function<void(const QString&)> done_;
    IMPLEMENT_REFCOUNTING(Chosen);
  };
  BrowserTab* tab = tabs_->activeTab();
  if (!tab || !tab->browser()) return;
  std::vector<CefString> filters;
  if (!filter.isEmpty()) filters.push_back(filter.toStdString());
  tab->browser()->GetHost()->RunFileDialog(mode, title.toStdString(),
                                           start.toStdString(), filters,
                                           new Chosen(std::move(done)));
}

namespace {
const CefRect kOverlayFolded(0, 0, 1, 1);
constexpr int kOverlayFade = 100;  // a little more than popup.html takes
}

void ViewsWindow::ensureOverlay() {
  if (!window_ || shutting_down_) return;
  if (overlay_controller_) return;
  overlay_fade_.setSingleShot(true);
  overlay_fade_.setInterval(kOverlayFade);
  overlay_fade_.callOnTimeout(this, &ViewsWindow::foldOverlay,
                              Qt::UniqueConnection);
  overlay_ui_ = new ChromeUiView(ChromePart::kTop, tabs_->isPrivate(),
                                 "thb://chrome/popup.html");
  overlay_view_ = overlay_ui_->Create();
  overlay_controller_ = window_->AddOverlayView(
      overlay_view_, CEF_DOCKING_MODE_CUSTOM, true);
  if (!overlay_controller_) {
    destroyOverlay();
    return;
  }
  overlay_ui_->setGotFocus([this]() { overlay_focused_ = true; });
  // It stays visible, folded into a corner while nothing is open. Making it
  // visible activates it, and what is being typed at that moment is lost.
  overlay_controller_->SetBounds(kOverlayFolded);
  overlay_controller_->SetVisible(true);
  returnFocus();
}

void ViewsWindow::returnFocus() {
  if (aside_open_) {
    aside_ui_view_->RequestFocus();
    return;
  }
  // The view that should have it may still count as focused, in which case
  // asking for it does nothing. So focus takes the way over the other one.
  BrowserTab* tab = tabs_->activeTab();
  CefRefPtr<CefBrowserView> page = tab ? tab->browserView() : nullptr;
  if (!top_ui_view_ || !page) return;
  if (focus_content_) {
    top_ui_view_->RequestFocus();
    page->RequestFocus();
  } else {
    chrome_asked_.start();
    page->RequestFocus();
    top_ui_view_->RequestFocus();
  }
}

void ViewsWindow::destroyOverlay() {
  overlay_ready_ = false;
  overlay_shown_ = false;
  if (CefRefPtr<CefOverlayController> controller = overlay_controller_) {
    overlay_controller_ = nullptr;
    controller->SetVisible(false);
    controller->Destroy();
  }
  if (CefRefPtr<ChromeUiView> ui = overlay_ui_) {
    overlay_ui_ = nullptr;
    ui->Close();
  }
  overlay_view_ = nullptr;
}

void ViewsWindow::showOverlay(const QString& type, const QJsonObject& params,
                              bool passive) {
  if (!window_ || shutting_down_) return;
  if (!overlay_type_.isEmpty()) closeOverlay();
  if (overlay_fade_.isActive()) foldOverlay();
  ensureOverlay();
  if (!overlay_controller_) return;

  overlay_type_ = type;
  overlay_params_ = params;
  overlay_passive_ = passive;
  BrowserTab* tab = frontTab();
  overlay_keeps_focus_ =
      passive || isSuggest(type) || (type == "prompt" && tab && !tab->prompts().isEmpty() &&
                  tab->prompts().first().kind == "permission");
  overlay_focused_ = false;
  overlay_opened_.start();
  overlay_w_ = type == "fill"    ? paramInt(params, "w", 260)
               : isSuggest(type) ? std::max(320, paramInt(params, "w", 320))
                               : panelWidth(type);

  const CefSize win = window_->GetSize();
  const int frame = std::max(0, frame_);
  const int chrome_bottom =
      frame + kToolbarHeight + (tabs_on_left_ ? 0 : kTabStripHeight);
  // Menus open where they were asked for; panels share one spot under the
  // toolbar, whichever way they were opened.
  overlay_x_ = win.width - frame - overlay_w_ - 8;
  overlay_y_ = chrome_bottom + 2;
  if (type == "tab" || type == "group" || type == "pageinfo" ||
      type == "favfolder" || type == "favmenu" || type == "pages" ||
      (type == "tabsearch" && tabs_on_left_) || isSuggest(type)) {
    overlay_x_ = frame + paramInt(params, "x", overlay_x_ - frame);
    overlay_y_ = frame + paramInt(params, "y", overlay_y_ - frame);
  } else if (type == "prompt") {
    overlay_x_ = frame + 8 + (tabs_on_left_ ? 224 : 0);
    if (aside_open_) {
      overlay_x_ += aside_frame_.x;
      overlay_y_ += aside_frame_.y + kAsideHeader;
    }
  } else if (type == "fullscreen") {
    overlay_x_ = (win.width - overlay_w_) / 2;
    overlay_y_ = 24;
  }
  overlay_x_ = std::clamp(overlay_x_, 4,
                          std::max(4, win.width - overlay_w_ - 4));

  const bool wants_typing =
      !passive &&
      (type == "logins" || type == "savelogin" || type == "tabsearch" ||
       type == "history" || type == "favedit");
  if (!passive && !isSuggest(type)) {
    // Pages ask for permissions while the user is typing into them. Taking the
    // focus then would send the rest of the text to the toolbar.
    if (!overlay_keeps_focus_) {
      // Leaving the page's focus alone would mean that clicking the page again
      // is not a focus change, and so would not dismiss the menu.
      if (top_ui_view_ && top_ui_view_->IsVisible()) {
        top_ui_view_->RequestFocus();
      }
      if (top_ui_) top_ui_->ExecuteJavaScript("window.thbBlur&&thbBlur()");
    }
    setOverlayKeys(type != "prompt", true);
    registerAccelerators();
  }
  updateDragRegions();
  sendOverlayOpen();
  if (wants_typing) overlay_view_->RequestFocus();
  notifyUi();
}

void ViewsWindow::sendOverlayOpen() {
  if (!overlay_ready_ || !overlay_ui_ || overlay_type_.isEmpty()) return;
  QJsonObject open = overlay_params_;
  open["type"] = overlay_type_;
  open["maxHeight"] =
      std::max(120, window_->GetSize().height - overlay_y_ - 12);
  QJsonObject state = stateJson(!isSuggest(overlay_type_));
  state["page"] = pageToolsJson();
  open["state"] = state;
  overlay_ui_->ExecuteJavaScript(
      "window.thbOpen&&thbOpen(" +
      QString::fromUtf8(QJsonDocument(open).toJson(QJsonDocument::Compact)) +
      ")");
}

void ViewsWindow::placeOverlay(int height) {
  if (!overlay_controller_ || overlay_type_.isEmpty()) return;
  const CefSize win = window_->GetSize();
  height = std::clamp(height, 32, std::max(32, win.height - 8));
  int y = std::max(4, std::min(overlay_y_, win.height - height - 4));
  // Above the field when there is no room below, never on top of it.
  if (overlay_type_ == "fill" && y < overlay_y_) {
    y = std::max(4, fill_above_ - height - 2);
  }
  overlay_controller_->SetBounds(CefRect(
      overlay_x_ - kOverlayMargin, y - kOverlayMargin,
      overlay_w_ + 2 * kOverlayMargin, height + 2 * kOverlayMargin));
  if (overlay_shown_) return;
  overlay_shown_ = true;
  if (overlay_passive_) {
    const QString type = overlay_type_;
    const int shown_for = type == "fullscreen"  ? 3000
                          : type == "savelogin" ? 20000
                          : type == "phonepage" ? 10000
                                                : 5000;
    QTimer::singleShot(shown_for, this,
                       [this, type]() {
                         if (overlay_passive_ && overlay_type_ == type) {
                           closeOverlay();
                         }
                       });
  }
}

void ViewsWindow::closeOverlay() {
  if (overlay_type_.isEmpty()) return;
  const bool had_keys = !overlay_passive_ && !isSuggest(overlay_type_);
  const bool had_focus =
      overlay_focused_ || (had_keys && !overlay_keeps_focus_);
  const bool fades = overlay_shown_ && !isSuggest(overlay_type_);
  overlay_type_.clear();
  if (had_keys) {
    setOverlayKeys(false, false);
    registerAccelerators();
  }
  overlay_params_ = QJsonObject();
  overlay_passive_ = false;
  overlay_shown_ = false;
  overlay_focused_ = false;
  if (fades) {
    overlay_fade_.start();
  } else {
    foldOverlay();
  }
  if (had_focus) returnFocus();
  if (overlay_ui_) {
    overlay_ui_->ExecuteJavaScript(
        fades ? "window.thbOpen&&thbOpen({type:'',fades:true})"
              : "window.thbOpen&&thbOpen({type:''})");
  }
  updateDragRegions();
  notifyUi();
}

void ViewsWindow::foldOverlay() {
  overlay_fade_.stop();
  if (overlay_controller_) overlay_controller_->SetBounds(kOverlayFolded);
  // Clicked on while it was going.
  if (overlay_focused_ && overlay_type_.isEmpty()) {
    overlay_focused_ = false;
    returnFocus();
  }
}

void ViewsWindow::setOverlayKeys(bool navigation, bool escape) {
  if (!window_) return;
  int id = kOverlayKeyBase;
  if (escape || page_fullscreen_) {
    window_->SetAccelerator(id, kEscapeKey, false, false, false, true);
  } else {
    window_->RemoveAccelerator(id);
  }
  for (const auto& [key, name] : kOverlayKeys) {
    ++id;
    if (navigation) {
      window_->SetAccelerator(id, key, false, false, false, true);
    } else {
      window_->RemoveAccelerator(id);
    }
  }
}

void ViewsWindow::syncPrompt() {
  BrowserTab* tab = frontTab();
  const bool pending = tab && !tab->prompts().isEmpty();
  if (pending) {
    if (overlay_type_ == "prompt") closeOverlay();
    showOverlay("prompt", QJsonObject());
  } else if (overlay_type_ == "prompt") {
    closeOverlay();
    if (focus_content_) focusContent();
  }
}

QJsonObject ViewsWindow::pageToolsJson() const {
  QJsonObject page;
  const BrowserTab* tab = tabs_->activeTab();
  if (!tab) return page;
  Vault* vault = Vault::instance();
  if (tab->isAgent() || tab->driven()) {
    page["driven"] = true;
  } else if (!tab->loginOrigin().isEmpty()) {
    QJsonArray users;
    for (const Login& login : vault->loginsFor(tab->loginOrigin())) {
      users.append(login.user);
    }
    page["loginOrigin"] = tab->loginOrigin();
    page["users"] = users;
  }
  if (tab->madeLogin()) {
    // Not the password: nothing that shows this needs it.
    QJsonObject made;
    made["origin"] = tab->madeLogin()->origin;
    made["user"] = tab->madeLogin()->user;
    made["known"] =
        vault->password(tab->madeLogin()->origin, tab->madeLogin()->user)
            .has_value();
    page["madeLogin"] = made;
  }
  page["language"] = tab->language();
  page["translated"] = !tab->translation().state.isEmpty();
  page["from"] = tab->translation().from;
  page["to"] = tab->translation().to;
  return page;
}

QJsonObject ViewsWindow::stateJson(bool full) const {
  BrowserTabs* tabs = tabs_;
  BrowserTab* active = tabs->activeTab();
  const QString active_url = active ? active->url() : QString();
  UserData* data = UserData::instance();

  QJsonArray tab_array;
  for (BrowserTab* tab : tabs->tabList()) {
    if (tab->isAside()) break;
    QJsonObject t;
    t["id"] = tab->id();
    t["title"] = shownTitle(tab);
    t["url"] = tab->url();
    t["favicon"] = tab->faviconUrl();
    t["active"] = tab->isActive();
    t["loading"] = tab->loading();
    t["discarded"] = tab->discarded();
    t["groupId"] = tab->groupId();
    t["pinned"] = tab->pinned();
    t["audible"] = tab->audible();
    t["muted"] = tab->muted();
    tab_array.append(t);
  }
  QJsonArray group_array;
  for (const TabGroup& group : tabs->groupList()) {
    if (tabs->isAsideGroup(group.id)) continue;
    QJsonObject g;
    g["id"] = group.id;
    g["title"] = group.title;
    g["color"] = group.color;
    g["collapsed"] = group.collapsed;
    group_array.append(g);
  }
  QJsonArray agent_array;
  for (const AgentSession& session : AllTabs::instance()->agentSessions()) {
    QJsonObject a;
    a["id"] = session.id;
    a["name"] = session.name;
    a["color"] = session.color;
    a["status"] = session.status;
    a["state"] = session.state;
    QJsonArray ids;
    for (int id : session.tab_ids) ids.append(id);
    a["tabIds"] = ids;
    agent_array.append(a);
  }
  QJsonArray dl_array;
  for (const DownloadEntry& d : AllTabs::instance()->downloads()) {
    if (d.is_private != tabs->isPrivate()) continue;
    QJsonObject o;
    o["id"] = static_cast<double>(d.id);
    o["name"] = d.name;
    o["path"] = d.path;
    o["state"] = d.state;
    o["paused"] = d.paused;
    o["note"] = d.note;
    o["again"] = d.url.startsWith("http");
    o["received"] = static_cast<double>(d.received);
    o["total"] = static_cast<double>(d.total);
    dl_array.append(o);
  }
  const double zoom_level = tabs->activeZoomLevel();
  const int zoom_percent =
      std::max(25, std::min(500, static_cast<int>(std::lround(std::pow(1.2, zoom_level) * 100.0))));

  QJsonObject window_obj;
  window_obj["maximized"] = window_ ? window_->IsMaximized() : false;
  window_obj["fullscreen"] = fullscreen_;

  QJsonObject settings = data->settingsJson();
  settings["parallelBrowserState"] = PbBridge::instance()->state();
  settings["parallelBrowserHolder"] = PbBridge::instance()->holder();

  settings["downloadsPath"] = QDir::toNativeSeparators(DownloadsDir());
  settings["sandbox"] = SandboxActive();
  const Vault* vault = Vault::instance();
  QJsonObject vault_obj;
  vault_obj["state"] = vault->state() == Vault::State::kOpen     ? "open"
                       : vault->state() == Vault::State::kLocked ? "locked"
                                                                 : "none";
  vault_obj["busy"] = vault->busy();
  vault_obj["damaged"] = vault->damaged();
  vault_obj["count"] = static_cast<int>(vault->logins().size());

  QJsonObject state;
  state["ok"] = true;
  state["vault"] = vault_obj;
  state["tabs"] = tab_array;
  state["groups"] = group_array;
  state["agents"] = agent_array;
  state["aside"] = asideJson();
  state["activeId"] = tabs->activeTabId();
  state["addressFocus"] = !focus_content_;
  state["layout"] = AllTabs::instance()->tabsPosition();
  state["private"] = tabs->isPrivate();
  state["windows"] = static_cast<int>(g_windows.size());
  state["canGoBack"] = tabs->canGoBack();
  state["canGoForward"] = tabs->canGoForward();
  state["loading"] = tabs->activeLoading();
  state["window"] = window_obj;
  if (full) {
    state["favorites"] = data->favoritesJson();
    state["history"] = data->historyJson(QString(), 120);
    state["historySize"] = static_cast<int>(data->history().size());
    state["workspaces"] = data->workspacesJson();
    state["closed"] = tabs->closedJson();
    QJsonArray others;
    for (const BrowserTabs* window : AllTabs::instance()->windows()) {
      if (window == tabs || window->isPrivate() != tabs->isPrivate()) continue;
      for (const BrowserTab* tab : window->tabList()) {
        if (tab->isAside()) break;
        others.append(QJsonObject{{"id", tab->id()},
                                  {"title", shownTitle(tab)},
                                  {"url", tab->url()},
                                  {"favicon", tab->faviconUrl()}});
      }
    }
    state["otherTabs"] = others;
  }
  QJsonObject phone = PhoneLink::instance()->json();
  if (!full) phone.remove("tabs");
  phone["tailnet"] = Tailnet::instance()->json();
  state["phone"] = phone;
  QJsonObject update = Updater::instance()->json();
  update["privateWindows"] = static_cast<int>(std::count_if(
      g_windows.cbegin(), g_windows.cend(),
      [](const ViewsWindow* window) { return window->tabs_->isPrivate(); }));
  state["update"] = update;
  state["downloads"] = dl_array;
  state["settings"] = settings;
  state["favoritesRevision"] = data->favoritesRevision();
  state["bookmarked"] = data->favoriteByUrl(active_url) != nullptr;
  state["zoomPercent"] = zoom_percent;
  state["overlay"] = overlay_passive_ ? QString() : overlay_type_;
  state["overlayFolder"] = paramString(overlay_params_, "folder");
  if (BrowserTab* front = frontTab(); front && !front->prompts().isEmpty()) {
    const TabPrompt& prompt = front->prompts().first();
    QJsonObject p;
    p["id"] = prompt.id;
    p["kind"] = prompt.kind;
    p["origin"] = prompt.origin;
    p["items"] = QJsonArray::fromStringList(prompt.items);
    state["prompt"] = p;
  }
  QJsonObject find_obj;
  find_obj["open"] = find_open_;
  find_obj["text"] = tabs->findText();
  find_obj["count"] = tabs->findCount();
  find_obj["ordinal"] = tabs->findOrdinal();
  find_obj["done"] = tabs->findDone();
  state["find"] = find_obj;
  return state;
}

QJsonObject ViewsWindow::handleChromeAction(const QJsonObject& params) {
  const QString op = paramString(params, "op");
  UserData* data = UserData::instance();
  BrowserTabs* tabs = tabs_;
  QJsonObject reply;
  reply["ok"] = true;
  if (op.startsWith("aside")) return asideAction(op, params);

  // Anything else that is done ends what the address bar offers.
  if (isSuggest(overlay_type_) && !op.startsWith("suggest") &&
      !op.startsWith("overlay") && op != "chromeFocus" && op != "theme" &&
      op != "takeFill" &&
      op != "restoreFocus" && op != "favorites") {
    closeOverlay();
  }

  if (op == "activate") {
    const int id = paramInt(params, "id");
    if (id == tabs->activeTabId()) {
      focusContent();
    } else if (tabs->tabById(id)) {
      tabs->setActiveById(id);
      updateContent();
    } else {
      for (ViewsWindow* other : std::as_const(g_windows)) {
        if (!other->tabs_->tabById(id) || !other->window_) continue;
        other->tabs_->setActiveById(id);
        if (other->window_->IsMinimized()) other->window_->Restore();
        other->window_->Activate();
        other->window_->BringToTop();
      }
    }
  } else if (op == "close") {
    tabs->closeTabById(paramInt(params, "id"));
  } else if (op == "closeOthers" || op == "closeBehind") {
    tabs->closeOtherTabs(paramInt(params, "id"), op == "closeBehind");
  } else if (op == "reopenClosed") {
    focus_content_ = true;
    if (!tabs->reopenClosedTab(paramInt(params, "key", 0))) {
      return errorReply("nothing to reopen");
    }
  } else if (op == "favoriteAll") {
    favoriteAll();
  } else if (op == "drop") {
    return drop(params);
  } else if (op == "takeTab") {
    const int id = paramInt(params, "id");
    BrowserTabs* from = AllTabs::instance()->windowOfTab(id);
    if (from && from != tabs) {
      for (ViewsWindow* window : std::as_const(g_windows)) {
        if (window->tabs_ == from) window->yieldFocus();
      }
      tabs->takeOver(from, id, paramInt(params, "index", -1), true);
      if (window_) {
        window_->Activate();
        window_->BringToTop();
      }
    }
  } else if (op == "openPages") {
    // The pages to go back or forward to, for the button that was held down.
    const BrowserTab* tab = tabs->activeTab();
    const QJsonArray pages =
        tab ? tab->entries(paramInt(params, "direction") < 0 ? -1 : 1)
            : QJsonArray();
    if (pages.isEmpty()) return errorReply("no pages");
    QJsonObject shown = params;
    shown["items"] = pages;
    showOverlay("pages", shown);
  } else if (op == "goPage") {
    if (BrowserTab* tab = tabs->activeTab()) {
      tab->goAway(paramInt(params, "steps", 0));
    }
    focusContent();
  } else if (op == "moveTab") {
    tabs->moveTabById(paramInt(params, "id"), paramInt(params, "index", 0));
  } else if (op == "newTab") {
    QString url = paramString(params, "url");
    if (url.isEmpty()) {
      openNewTab();
    } else {
      focus_content_ = true;
      tabs->createTab(url);
    }
    reply["id"] = tabs->activeTabId();
  } else if (op == "navigate") {
    QString raw = paramString(params, "url").trimmed();
    if (raw.isEmpty()) return errorReply("empty url");
    raw = ResolveAddressInput(
        raw, UserData::instance()->settings().search_engine);
    if (paramBool(params, "newTab")) {
      focus_content_ = true;
      tabs->createTab(raw);
    } else {
      tabs->navigate(raw);
      focusContent();
    }
  } else if (op == "openUrl") {
    const QString url = ResolveAddressInput(
        paramString(params, "url"),
        UserData::instance()->settings().search_engine);
    if (url.isEmpty()) return errorReply("empty url");
    if (!openElsewhere({url}, paramString(params, "where"))) {
      return errorReply("where must be tab or window");
    }
  } else if (op == "back" || op == "forward") {
    const QString where = paramString(params, "where");
    if (!where.isEmpty()) {
      const BrowserTab* tab = tabs->activeTab();
      const QString url = tab ? tab->urlAway(op == "back" ? -1 : 1) : QString();
      if (!url.isEmpty()) openElsewhere({url}, where);
      return reply;
    }
    if (op == "back") {
      tabs->goBack();
    } else {
      tabs->goForward();
    }
    focusContent();
  } else if (op == "reload") {
    const int id = paramInt(params, "id", tabs->activeTabId());
    const BrowserTab* tab = tabs->tabById(id);
    // Into another tab: the same page once more.
    if (tab && openElsewhere({tab->url()}, paramString(params, "where"))) {
      return reply;
    }
    tabs->reloadTab(id, paramBool(params, "hard"));
    if (id == tabs->activeTabId()) focusContent();
  } else if (op == "stop") {
    tabs->stop();
  } else if (op == "setLayout") {
    const QString layout = paramString(params, "layout").toLower();
    if (!AllTabs::instance()->setTabsPosition(layout)) {
      return errorReply("layout must be top or left");
    }
  } else if (op == "toggleLayout") {
    AllTabs* all = AllTabs::instance();
    all->setTabsPosition(all->tabsPosition() == "left" ? "top" : "left");
  } else if (op == "groupCreate") {
    int tab_id = paramInt(params, "tabId", -1);
    if (tab_id < 0 && tabs->activeTab()) tab_id = tabs->activeTab()->id();
    QVariantList ids;
    if (tab_id > 0) ids.append(tab_id);
    const int gid = tabs->createGroup(paramString(params, "title"),
                                      paramString(params, "color"), ids);
    reply["groupId"] = gid;
  } else if (op == "groupUngroup") {
    const int gid = paramInt(params, "groupId");
    const int tab_id = paramInt(params, "tabId");
    if (gid > 0) {
      tabs->ungroupGroup(gid);
    } else if (tab_id > 0) {
      tabs->setTabGroup(tab_id, 0);
    } else if (BrowserTab* active = tabs->activeTab()) {
      if (active->groupId() != 0) tabs->setTabGroup(active->id(), 0);
    }
  } else if (op == "groupClose") {
    tabs->closeGroup(paramInt(params, "groupId"));
  } else if (op == "groupCollapse") {
    tabs->setGroupCollapsed(paramInt(params, "groupId"),
                            paramBool(params, "collapsed"));
  } else if (op == "groupUpdate") {
    const int gid = paramInt(params, "groupId");
    if (params.contains("title")) {
      tabs->setGroupTitle(gid, paramString(params, "title"));
    }
    if (params.contains("color")) {
      tabs->setGroupColor(gid, paramString(params, "color"));
    }
  } else if (op == "agentControl") {
    const bool user = paramBool(params, "user");
    AllTabs::instance()->requestAgentControl(paramString(params, "id"), user);
    closeOverlay();
    if (user) focusContent();
  } else if (op == "setTabGroup") {
    tabs->setTabGroup(paramInt(params, "tabId"), paramInt(params, "groupId", 0));
  } else if (op == "openFind") {
    closeOverlay();
    openFind();
  } else if (op == "find") {
    tabs->startFind(paramString(params, "text"), true,
                    paramBool(params, "matchCase"));
  } else if (op == "findNext") {
    tabs->findNext(!params.contains("forward") || paramBool(params, "forward"));
  } else if (op == "findClose") {
    closeFind();
    focusContent();
  } else if (op == "focusContent") {
    focusContent();
  } else if (op == "restoreFocus") {
    if (focus_content_ && overlay_type_.isEmpty()) focusContent();
  } else if (op == "chromeFocus") {
    // The user clicked into an input of the chrome page.
    focus_content_ = false;
  } else if (op == "suggest") {
    return suggest(params);
  } else if (op == "suggestForget") {
    data->forgetAddress(paramString(params, "url"));
    if (top_ui_) {
      top_ui_->ExecuteJavaScript("window.thbAskAgain&&thbAskAgain()");
    }
    return reply;
  } else if (op == "takeFill") {
    takeFill(paramInt(params, "index", 0));
    focusContent();
    return reply;
  } else if (op == "suggestSelect") {
    chosen_offer_ = paramInt(params, "index", 0);
    if (overlay_type_ == "suggest" && overlay_ui_) {
      overlay_ui_->ExecuteJavaScript(QStringLiteral("window.thbSelect&&thbSelect(%1)")
                                         .arg(paramInt(params, "index")));
    }
    return reply;
  } else if (op == "printPdf") {
    savePage(PageFile::kPdf);
  } else if (op == "savePage") {
    savePage(PageFile::kPage);
  } else if (op == "capture") {
    savePage(paramBool(params, "whole") ? PageFile::kLongPicture
                                        : PageFile::kPicture);
  } else if (op == "openSettings") {
    const QString section = paramString(params, "section");
    tabs->createTab(section.isEmpty() ? QString(kSettingsUrl)
                                      : kSettingsUrl + QString("#" + section));
    reply["id"] = tabs->activeTabId();
  } else if (op == "openOverlay") {
    const QString type = paramString(params, "type");
    if (paramBool(params, "toggle") && overlay_type_ == type &&
        paramString(overlay_params_, "folder") ==
            paramString(params, "folder") &&
        !overlay_passive_) {
      closeOverlay();
      focusContent();
    } else {
      showOverlay(type, params);
    }
  } else if (op == "overlayReady") {
    overlay_ready_ = true;
    if (overlay_ui_) overlay_ui_->MakeTransparent();
    sendOverlayOpen();
  } else if (op == "overlaySize") {
    if (paramString(params, "type") == overlay_type_) {
      placeOverlay(paramInt(params, "height", 80));
    }
  } else if (op == "overlayInput") {
    // Let text fields inside a panel receive Enter and the arrow keys.
    if (!overlay_type_.isEmpty() && !overlay_passive_) {
      setOverlayKeys(!paramBool(params, "active"), true);
    }
  } else if (op == "overlayHold") {
    overlay_passive_ = false;  // the pointer is on it: do not auto-close
    setOverlayKeys(false, true);
  } else if (op == "closeOverlay") {
    // Late news of a panel that is gone must not close or focus anything.
    const QString panel = paramString(params, "panel");
    if (overlay_type_.isEmpty() ||
        (!panel.isEmpty() && panel != overlay_type_)) {
      return reply;
    }
    if (overlay_type_ == "prompt" && frontTab() &&
        !frontTab()->prompts().isEmpty()) {
      frontTab()->dismissPrompt(frontTab()->prompts().first().id);
    }
    closeOverlay();
    if (!paramBool(params, "keepFocus")) focusContent();
  } else if (op == "answerPrompt") {
    if (BrowserTab* tab = frontTab()) {
      tab->answerPrompt(paramInt(params, "id"), paramBool(params, "ok"),
                        paramString(params, "user"),
                        paramString(params, "password"));
    }
  } else if (op == "openDownload" || op == "showDownload") {
    const DownloadEntry* d = AllTabs::instance()->download(
        paramString(params, "id").toLongLong());
    if (!d || d->state != "completed" || !QFileInfo::exists(d->path)) {
      return errorReply("파일을 찾을 수 없습니다");
    }
    OpenInDesktop(d->path, op == "showDownload");
  } else if (op == "pauseDownload") {
    AllTabs::instance()->pauseDownload(paramString(params, "id").toLongLong(),
                                       paramBool(params, "pause"));
  } else if (op == "retryDownload") {
    const DownloadEntry* d = AllTabs::instance()->download(
        paramString(params, "id").toLongLong());
    BrowserTab* tab = tabs->activeTab();
    if (!d || !d->url.startsWith("http") || !tab || !tab->browser()) {
      return errorReply("nothing to download");
    }
    const QString url = d->url;
    AllTabs::instance()->forgetDownload(d->id);
    tab->browser()->GetHost()->StartDownload(url.toStdString());
  } else if (op == "forgetDownload") {
    AllTabs::instance()->forgetDownload(paramString(params, "id").toLongLong());
  } else if (op == "cancelDownload") {
    AllTabs::instance()->cancelDownload(
        paramString(params, "id").toLongLong());
  } else if (op == "clearDownloads") {
    AllTabs::instance()->clearFinishedDownloads(tabs->isPrivate());
  } else if (op == "editFavorite") {
    editFavorite();
  } else if (op == "favorites") {
    reply["favorites"] = data->favoritesJson();
    reply["revision"] = data->favoritesRevision();
    return reply;
  } else if (op == "openFavorite") {
    openFavorite(paramInt(params, "id"), paramString(params, "where"));
  } else if (op == "updateFavorite") {
    const int id = paramInt(params, "id");
    data->updateFavorite(id, paramString(params, "title"),
                         paramString(params, "url"));
    const Favorite* item = data->favoriteById(id);
    const int parent = paramInt(params, "parent");
    if (item && parent >= 0 && item->parent != parent) {
      data->moveFavorite(id, parent, 0);
    }
  } else if (op == "moveFavorite") {
    data->moveFavorite(paramInt(params, "id"), paramInt(params, "parent", 0),
                       paramInt(params, "before", 0));
  } else if (op == "addFolder") {
    reply["id"] = data->addFolder(paramString(params, "title"),
                                  paramInt(params, "parent", 0));
  } else if (op == "removeFavorite") {
    data->removeFavorite(paramInt(params, "id"));
  } else if (op == "importSources") {
    QJsonArray sources;
    for (const ImportSource& source : FindImportSources()) {
      QJsonObject o;
      o["id"] = source.id;
      o["name"] = source.name;
      o["browser"] = source.browser;
      sources.append(o);
    }
    reply["sources"] = sources;
    return reply;
  } else if (op == "import") {
    const QString wanted = paramString(params, "source");
    for (const ImportSource& source : FindImportSources()) {
      if (source.id != wanted) continue;
      return importFrom(source, paramString(params, "what").split(','));
    }
    return errorReply("no such source");
  } else if (op == "importFile") {
    importFile(paramString(params, "what") == "passwords");
  } else if (op == "searchHistory") {
    reply["history"] = data->historyJson(paramString(params, "text"), 200);
    return reply;
  } else if (op == "clearData") {
    return clearData(params);
  } else if (op == "refresh") {
    QJsonObject state = stateJson(true);
    state["page"] = pageToolsJson();
    reply["state"] = state;
    return reply;
  } else if (op == "agentCommand") {
    const QString what = paramString(params, "do");
    const QString error = what == "install"  ? InstallAgentCommand()
                          : what == "remove" ? RemoveAgentCommand()
                                             : QString();
    reply["command"] = AgentCommandState();
    if (!error.isEmpty()) reply["message"] = error;
  } else if (op == "result") {
    const int id = paramInt(params, "id");
    if (!g_operations.contains(id)) return errorReply("no such operation");
    if (!g_operations.value(id).isEmpty()) return g_operations.take(id);
    reply["done"] = false;
    return reply;
  } else if (op == "site") {
    BrowserTab* tab = tabs->activeTab();
    const QString origin = tab ? OriginOf(tab->url()) : QString();
    reply["origin"] = origin;
    if (!origin.isEmpty()) {
      reply["permissions"] = SitePermissions(
          AllTabs::instance()->context(tabs->isPrivate()), origin);
    }
    return reply;
  } else if (op == "permissions") {
    reply["permissions"] = AllSitePermissions(
        AllTabs::instance()->context(tabs->isPrivate()));
    return reply;
  } else if (op == "setPermission") {
    CefRefPtr<CefRequestContext> context =
        AllTabs::instance()->context(tabs->isPrivate());
    const QString origin = paramString(params, "origin");
    if (!SetSitePermission(context, origin, paramString(params, "kind"),
                           paramString(params, "value"))) {
      return errorReply("no such permission");
    }
    reply["permissions"] = SitePermissions(context, origin);
    return reply;
  } else if (op == "clearSite") {
    BrowserTab* tab = tabs->activeTab();
    const QString origin = tab ? OriginOf(tab->url()) : QString();
    if (origin.isEmpty() || !tab->browser()) return errorReply("not a site");
    const int operation = StartOperation();
    ClearSiteData(tab->browser()->GetHost(), {origin},
                  [operation, id = tab->id()]() {
                    FinishOperation(operation, true);
                    BrowserTabs* window = AllTabs::instance()->windowOfTab(id);
                    if (window) window->reloadTab(id, false);
                  });
    reply["operation"] = operation;
    return reply;
  } else if (op == "chooseDownloadDir") {
    chooseFile(FILE_DIALOG_OPEN_FOLDER, QStringLiteral("다운로드 폴더 선택"),
               DownloadsDir(), QString(), [](const QString& path) {
                 UserData::instance()->setSetting("downloadDir", path);
               });
  } else if (op == "translatePage") {
    if (BrowserTab* tab = tabs->tabById(paramInt(params, "tabId"))) {
      tab->translate(paramString(params, "from"), paramString(params, "to"));
    }
  } else if (op == "showOriginal") {
    if (BrowserTab* tab = tabs->activeTab()) tab->showOriginal();
  } else if (op == "translated") {
    if (BrowserTab* tab =
            AllTabs::instance()->tabById(paramInt(params, "tab"))) {
      QJsonObject done;
      done["id"] = paramInt(params, "id");
      done["texts"] = params.value("texts");
      tab->putTranslated(paramString(params, "frame"),
                         QString::fromUtf8(QJsonDocument(done).toJson(
                             QJsonDocument::Compact)));
    }
    return reply;
  } else if (op == "lendGesture") {
    // A click only counts for a few seconds, and downloading takes longer.
    if (overlay_ui_) overlay_ui_->ExecuteAsUser("window.thbGesture&&thbGesture()");
    return reply;
  } else if (op == "updateTranslator") {
    CefRefPtr<CefComponentUpdater> updater =
        CefComponentUpdater::GetComponentUpdater();
    if (!updater) return errorReply("no updater");
    const int operation = StartOperation();
    updater->Update(kTranslatorId, CEF_COMPONENT_UPDATE_PRIORITY_FOREGROUND,
                    new TranslatorUpdate(operation));
    reply["operation"] = operation;
    return reply;
  } else if (op == "setShortcut") {
    const QString error =
        data->setShortcut(paramInt(params, "index"), paramString(params, "title"),
                          paramString(params, "url"));
    if (!error.isEmpty()) return errorReply(error);
  } else if (op == "moveShortcut") {
    data->moveShortcut(paramInt(params, "from"), paramInt(params, "to"));
  } else if (op == "removeShortcut") {
    data->removeShortcut(paramInt(params, "index"));
  } else if (op == "removeHistory") {
    data->removeVisit(paramString(params, "url"),
                      paramString(params, "time").toLongLong());
  } else if (op == "saveWorkspace") {
    QStringList urls;
    for (BrowserTab* tab : tabs->tabList()) {
      if (!tab->url().isEmpty() && !isInternalUiUrl(tab->url())) {
        urls.append(tab->url());
      }
    }
    if (urls.isEmpty()) return errorReply("저장할 탭이 없습니다");
    reply["id"] = data->addWorkspace(paramString(params, "name"), urls);
  } else if (op == "openWorkspace") {
    const int id = paramInt(params, "id");
    for (const Workspace& ws : data->workspaces()) {
      if (ws.id != id) continue;
      QVariantList ids;
      for (const QString& url : ws.urls) {
        tabs->createTab(url);
        if (tabs->activeTab()) ids.append(tabs->activeTab()->id());
      }
      if (!ids.isEmpty()) {
        reply["groupId"] = tabs->createGroup(ws.name, "", ids);
      }
      break;
    }
  } else if (op == "removeWorkspace") {
    data->removeWorkspace(paramInt(params, "id"));
  } else if (op == "setSetting") {
    const QString error = data->setSetting(paramString(params, "key"),
                                           paramString(params, "value"));
    if (!error.isEmpty()) return errorReply(error);
  } else if (op == "linkEnd") {
    const bool was_linked = PhoneLink::instance()->linked();
    PhoneLink::instance()->unlink();
    // Or it would be back in a moment. This also ends a link that was only
    // waiting for the phone.
    if (was_linked) Tailnet::instance()->setAuto(false);
  } else if (op == "linkAuto") {
    Tailnet::instance()->setAuto(paramBool(params, "on"));
  } else if (op == "linkLook") {
    Tailnet::instance()->look();
  } else if (op == "linkFavorites") {
    PhoneLink::instance()->setSyncFavorites(paramBool(params, "on"));
  } else if (op == "linkLogins") {
    PhoneLink::instance()->setSyncLogins(paramBool(params, "on"));
  } else if (op == "linkTabs") {
    PhoneLink::instance()->askForTabs();
  } else if (op == "linkVault") {
    if (!PhoneLink::instance()->sendVault()) {
      return errorReply(QStringLiteral("보낼 금고가 없습니다"));
    }
  } else if (op == "linkSend") {
    BrowserTab* tab = params.contains("id") ? tabs->tabById(paramInt(params, "id"))
                                            : tabs->activeTab();
    if (!tab || tabs->isPrivate() ||
        !PhoneLink::instance()->sendPage(tab->url(), tab->title())) {
      return errorReply(QStringLiteral("이 페이지는 보낼 수 없습니다"));
    }
  } else if (op == "zoomIn" || op == "zoomOut" || op == "zoomReset") {
    BrowserTab* tab = tabs->activeTab();
    if (tab && tab->browser()) {
      tab->browser()->GetHost()->Zoom(op == "zoomIn"    ? CEF_ZOOM_COMMAND_IN
                                      : op == "zoomOut" ? CEF_ZOOM_COMMAND_OUT
                                                        : CEF_ZOOM_COMMAND_RESET);
    }
  } else if (op == "devTools") {
    if (BrowserTab* tab = tabs->activeTab()) tab->toggleDevTools();
  } else if (op == "toggleFullscreen") {
    setFullscreen(!fullscreen_);
  } else if (op == "windowMinimize") {
    if (window_) window_->Minimize();
  } else if (op == "windowMaximize") {
    if (window_) {
      if (window_->IsMaximized()) {
        window_->Restore();
      } else {
        window_->Maximize();
      }
    }
  } else if (op == "windowClose") {
    if (window_) window_->Close();
  } else if (op == "newWindow") {
    WindowOptions options;
    options.is_private = paramBool(params, "private");
    if (params.contains("url")) options.urls = {paramString(params, "url")};
    open(options);
  } else if (op == "tabToWindow") {
    if (params.contains("px") &&
        dropTabElsewhere(paramInt(params, "id"),
                         CefPoint(paramInt(params, "px"),
                                  paramInt(params, "py")))) {
      return reply;
    }
    WindowOptions options;
    options.is_private = tabs->isPrivate();
    options.take_tab = paramInt(params, "id");
    if (params.contains("x")) {
      options.has_place = true;
      options.place = {paramInt(params, "x"), paramInt(params, "y")};
    }
    // The only one would leave an empty window behind.
    if (tabs->tabById(options.take_tab) && tabs->stripCount() > 1) {
      open(options);
    }
  } else if (op == "pinTab") {
    tabs->setTabPinned(paramInt(params, "id"), paramBool(params, "pinned"));
  } else if (op == "muteTab") {
    if (BrowserTab* tab = tabs->tabById(paramInt(params, "id"))) {
      tab->setMuted(paramBool(params, "muted"));
    }
  } else if (op == "theme") {
    const bool dark = paramBool(params, "dark");
    if (dark != ChromeIsDark()) {
      SetChromeIsDark(dark);
      for (ViewsWindow* window : std::as_const(g_windows)) {
        window->updateColors();
      }
    }
    return reply;
  } else if (op == "updateCheck") {
    Updater::instance()->check();
  } else if (op == "updateFetch") {
    Updater::instance()->fetch();
  } else if (op == "updateRestart") {
    if (!Updater::instance()->ready()) return errorReply("no update");
    Updater::instance()->openAgain();
    quit();
  } else if (op == "quit") {
    quit();
  } else {
    const QJsonObject answer = vaultAction(op, params);
    if (answer.isEmpty()) return errorReply("unknown action: " + op);
    if (!answer["ok"].toBool() || op == "vaultLogins") return answer;
    reply = answer;
  }
  notifyUi();
  return reply;
}

QJsonObject ViewsWindow::handleChromeApi(const QString& path,
                                         const QJsonObject& params,
                                         const BrowserTab* asking) {
  // Pages of ours are the user's to operate. A program has the sockets for what
  // it may do, and gets no further by way of a page in a tab it drives.
  const bool limited = asking && (asking->isAgent() || asking->driven());
  if (path == "/api/state") {
    if (!asking) {
      QJsonObject state = stateJson(paramBool(params, "full"));
      state["page"] = pageToolsJson();
      return state;
    }
    QJsonObject state = stateJson(paramBool(params, "full") && !limited);
    // For the new tab page.
    if (!tabs_->isPrivate()) {
      state["shortcuts"] = UserData::instance()->shortcutsJson();
    }
    state["limited"] = limited;
    if (limited) {
      state["vault"] = QJsonObject{{"state", "hidden"}};
      state["phone"] = QJsonObject{{"state", "hidden"}};
    }
    return state;
  }
  if (path == "/api/action") {
    const QString op = paramString(params, "op");
    if (limited && op != "navigate" && op != "newTab" && op != "theme") {
      return errorReply("not for agents");
    }
    return handleChromeAction(params);
  }
  return errorReply("unknown api");
}

void ViewsWindow::OnWindowDestroyed(CefRefPtr<CefWindow> window) {
  link_address_.detach();
  searches_.cancel();
  overlay_controller_ = nullptr;
  overlay_ui_ = nullptr;
  overlay_view_ = nullptr;
  top_ui_ = nullptr;
  top_ui_view_ = nullptr;
  sidebar_ui_ = nullptr;
  sidebar_ui_view_ = nullptr;
  aside_ui_ = nullptr;
  aside_ui_view_ = nullptr;
  aside_pages_ = nullptr;
  aside_slot_ = nullptr;
  aside_layer_ = nullptr;
  aside_open_ = false;
  has_top_part_ = false;
  window_ = nullptr;
  shown_view_ = nullptr;
  content_views_.clear();
  right_column_ = nullptr;
  content_ = nullptr;
  root_layout_ = nullptr;
  right_layout_ = nullptr;
  AllTabs::instance()->remove(tabs_);
  tabs_->windowGone();
  g_windows.removeOne(this);
  destroyed_ = true;
  if (g_windows.isEmpty()) QuitApp();
}
