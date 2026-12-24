#include "views_window.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>
#include <QSaveFile>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <cmath>
#include <algorithm>

#include "app.h"
#include "browser_tab.h"
#include "browser_tabs.h"
#include "include/base/cef_callback.h"
#include "include/cef_request_context.h"
#include "include/cef_values.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_fill_layout.h"
#include "include/wrapper/cef_closure_task.h"
#include "pb_bridge.h"
#include "url_util.h"

namespace {

constexpr const char* kNewTabUrl = "thb://chrome/newtab.html";
constexpr const char* kSettingsUrl = "thb://chrome/settings.html";

constexpr int kTabStripHeight = 40;
constexpr int kToolbarHeight = 46;
constexpr int kResizeBorder = 4;
constexpr int kOverlayMargin = 12;  // transparent room for the panel shadow

struct Shortcut {
  const char* name;
  int key;  // Windows virtual key code
  bool ctrl;
  bool shift;
  bool alt;
  bool reserved;  // handled before the page can see it
};

constexpr Shortcut kShortcuts[] = {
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
    {"focusAddress", 'L', true, false, false, false},
    {"focusAddress", 'D', false, false, true, false},
    {"focusAddress", 0x75, false, false, false, false},  // F6
    {"reload", 'R', true, false, false, false},
    {"reload", 0x74, false, false, false, false},        // F5
    {"hardReload", 'R', true, true, false, false},
    {"hardReload", 0x74, true, false, false, false},
    {"hardReload", 0x74, false, true, false, false},
    {"back", 0x25, false, false, true, false},
    {"forward", 0x27, false, false, true, false},
    {"find", 'F', true, false, false, false},
    {"findNext", 0x72, false, false, false, false},      // F3
    {"findPrevious", 0x72, false, true, false, false},
    {"findNext", 'G', true, false, false, false},
    {"findPrevious", 'G', true, true, false, false},
    {"print", 'P', true, false, false, false},
    {"favorite", 'D', true, false, false, false},
    {"favorites", 'O', true, true, false, false},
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
    {"fullscreen", 0x7A, false, false, false, true},     // F11
    {"menu", 'F', false, false, true, false},            // Alt+F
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
  if (type == "print" || type == "prompt") return 360;
  return 380;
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

class PdfPrintCallback : public CefPdfPrintCallback {
 public:
  PdfPrintCallback(BrowserTabs* manager, qint64 id, QString name, QString path)
      : manager_(manager), id_(id), name_(std::move(name)), path_(std::move(path)) {}
  void OnPdfPrintFinished(const CefString& path, bool ok) override {
    const QString done_path =
        path.ToString().empty() ? path_ : QString::fromStdString(path.ToString());
    manager_->updateDownload(id_, name_, done_path, ok ? "completed" : "canceled",
                             0, 0);
  }
  IMPLEMENT_REFCOUNTING(PdfPrintCallback);

 private:
  BrowserTabs* manager_;
  qint64 id_;
  QString name_;
  QString path_;
};

}  // namespace

ViewsWindow::ViewsWindow(QObject* parent) : QObject(parent) {
  save_timer_.setSingleShot(true);
  save_timer_.setInterval(500);
  connect(&save_timer_, &QTimer::timeout, this, &ViewsWindow::writeUiState);

  BrowserTabs* tabs = BrowserTabs::instance();
  connect(tabs, &BrowserTabs::tabsChanged, this, [this]() {
    scheduleUpdateContent();
    notifyUi();
    saveUiState();
  });
  connect(tabs, &BrowserTabs::activeChanged, this,
          &ViewsWindow::scheduleUpdateContent);
  connect(tabs, &BrowserTabs::activeMetaChanged, this, &ViewsWindow::notifyUi);
  connect(tabs, &BrowserTabs::groupsChanged, this, [this]() {
    notifyUi();
    saveUiState();
  });
  connect(tabs, &BrowserTabs::agentsChanged, this, &ViewsWindow::notifyUi);
  connect(tabs, &BrowserTabs::tabCreated, this,
          [this](int) { updateContent(); });
  connect(tabs, &BrowserTabs::tabBrowserReady, this, [this](int id) {
    scheduleUpdateContent();
    if (focus_content_ && id == BrowserTabs::instance()->activeTabId()) {
      focusContent();
    }
  });
  connect(tabs, &BrowserTabs::tabsPositionChanged, this, [this]() {
    scheduleApplyLayout();
    saveUiState();
  });
  connect(tabs, &BrowserTabs::tabMetaChanged, this, [this](int id) {
    BrowserTab* tab = BrowserTabs::instance()->tabById(id);
    if (!tab || tab->loading() || tab->isAgent() || tab->discarded()) return;
    if (!isInternalUiUrl(tab->url())) {
      recordHistory(tab->url(), tab->title());
    }
  });
  connect(tabs, &BrowserTabs::tabFocused, this, [this](int) {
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
    if (id == tabs->activeTabId()) refocus();
  });
  connect(tabs, &BrowserTabs::promptsChanged, this,
          [this](int) { syncPrompt(); });
  connect(tabs, &BrowserTabs::downloadsChanged, this, &ViewsWindow::notifyUi);
  connect(tabs, &BrowserTabs::findChanged, this, &ViewsWindow::notifyUi);
  connect(tabs, &BrowserTabs::downloadStarted, this, [this]() {
    if (overlay_type_.isEmpty()) {
      showOverlay("downloads", QJsonObject(), true);
    }
  });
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
  connect(tabs, &BrowserTabs::copyRequested, this, &ViewsWindow::copyText);
  connect(tabs, &BrowserTabs::searchRequested, this,
          [this](const QString& text) {
            BrowserTabs::instance()->createTab(SearchUrl(text, search_engine_));
          });
  connect(tabs, &BrowserTabs::shortcut, this, &ViewsWindow::runShortcut);
  connect(PbBridge::instance(), &PbBridge::changed, this,
          &ViewsWindow::notifyUi);
  // The tab destroys its view itself; see DestroyBrowserView().
  const auto forget_view = [this](int id) {
    BrowserTab* tab = BrowserTabs::instance()->tabById(id);
    CefRefPtr<CefBrowserView> view = tab ? tab->browserView() : nullptr;
    if (!view) return;
    for (int i = content_views_.size() - 1; i >= 0; --i) {
      if (content_views_.at(i)->IsSame(view)) content_views_.removeAt(i);
    }
    if (shown_view_ && shown_view_->IsSame(view)) shown_view_ = nullptr;
  };
  connect(tabs, &BrowserTabs::tabWillClose, this, forget_view);
  connect(tabs, &BrowserTabs::tabWillDiscard, this, forget_view);
}

ViewsWindow::~ViewsWindow() {
  ClearChromeApiHandler();
}

void ViewsWindow::Create(const QStringList& initialUrls) {
  initial_urls_ = initialUrls;
  loadUiState();  // before CreateTopLevelWindow, which asks for the size
  CefWindow::CreateTopLevelWindow(CefRefPtr<CefWindowDelegate>(this));
}

void ViewsWindow::OnWindowCreated(CefRefPtr<CefWindow> window) {
  window_ = window;
  SetChromeApiHandler([this](const QString& path, const QJsonObject& params) {
    return handleChromeApi(path, params);
  });
  buildUi();
  registerAccelerators();
  window->CenterWindow(CefSize(window_width_, window_height_));
  if (window_maximized_) window->Maximize();
  window->Show();

  restoreSession();
  for (const QString& url : initial_urls_) {
    BrowserTabs::instance()->createTab(url);
  }
  SetRelaunchHandler([this](const QStringList& urls) { onRelaunch(urls); });
  if (BrowserTabs::instance()->tabList().isEmpty()) openNewTab();
}

void ViewsWindow::onRelaunch(const QStringList& urls) {
  if (!window_ || shutting_down_) return;
  for (const QString& url : urls) BrowserTabs::instance()->createTab(url);
  if (urls.isEmpty()) openNewTab();
  if (window_->IsMinimized()) window_->Restore();
  window_->Activate();
  window_->BringToTop();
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
  // Save while the tabs still exist; closing browsers must not empty the list.
  writeUiState();
  shutting_down_ = true;
  BrowserTabs::instance()->setShuttingDown(true);
  return true;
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
  saveUiState();
  if (!overlay_type_.isEmpty() && !overlay_passive_ &&
      overlay_type_ != "prompt") {
    closeOverlay();
  }
}

void ViewsWindow::registerAccelerators() {
  int id = 1;
  for (const Shortcut& s : kShortcuts) {
    // An open menu owns the keyboard, so nothing goes to the page first.
    window_->SetAccelerator(id++, s.key, s.shift, s.ctrl, s.alt,
                            s.reserved || !overlay_type_.isEmpty());
  }
}

bool ViewsWindow::OnAccelerator(CefRefPtr<CefWindow> window, int command_id) {
  if (command_id == kOverlayKeyBase) {  // Escape
    if (!overlay_type_.isEmpty() && overlay_type_ != "fullscreen") {
      if (overlay_type_ == "prompt") {
        if (BrowserTab* tab = BrowserTabs::instance()->activeTab()) {
          if (!tab->prompts().isEmpty()) {
            tab->answerPrompt(tab->prompts().first().id, false);
          }
        }
        return true;
      }
      closeOverlay();
      if (focus_content_) focusContent();
    } else if (page_fullscreen_) {
      BrowserTab* tab = BrowserTabs::instance()->activeTab();
      if (tab && tab->browser()) {
        tab->browser()->GetHost()->ExitFullscreen(true);
      }
    }
    return true;
  }
  if (command_id > kOverlayKeyBase) {
    const int index = command_id - kOverlayKeyBase - 1;
    if (index < static_cast<int>(std::size(kOverlayKeys)) && overlay_ui_) {
      overlay_ui_->ExecuteJavaScript(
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
  BrowserTabs* tabs = BrowserTabs::instance();
  BrowserTab* active = tabs->activeTab();
  const QString open_panel = overlay_passive_ ? QString() : overlay_type_;
  if (!open_panel.isEmpty() && open_panel != "prompt") closeOverlay();
  const auto toggle_panel = [&](const char* type) {
    if (open_panel != QLatin1String(type)) showOverlay(type, QJsonObject());
  };

  if (name == "newTab") {
    openNewTab();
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
    tabs->setActiveIndex(tabs->tabList().size() - 1);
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
  } else if (name == "find") {
    openFind();
  } else if (name == "findNext" || name == "findPrevious") {
    if (tabs->findText().isEmpty()) {
      openFind();
    } else {
      tabs->findNext(name == "findNext");
    }
  } else if (name == "print") {
    toggle_panel("print");
  } else if (name == "favorite") {
    if (active) {
      toggleFavoriteForUrl(active->url(), active->title(),
                           active->faviconUrl());
      notifyUi();
    }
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
  }
}

void ViewsWindow::openNewTab() {
  // The address bar is where the user types next, so it takes focus before the
  // tabs change. Otherwise hiding the old page hands focus to the new one, which
  // then swallows the first characters.
  focus_content_ = false;
  if (top_ui_view_ && top_ui_view_->IsVisible()) top_ui_view_->RequestFocus();
  BrowserTabs::instance()->createTab(new_tab_blank_ ? "about:blank"
                                                    : kNewTabUrl);
  focusAddress();
}

void ViewsWindow::focusContent() {
  focus_content_ = true;
  if (peek_chrome_) {
    peek_chrome_ = false;
    updateFullscreenChrome();
  }
  if (top_ui_) top_ui_->ExecuteJavaScript("window.thbBlur&&thbBlur()");
  BrowserTab* tab = BrowserTabs::instance()->activeTab();
  if (!tab || !tab->browserView()) return;
  tab->browserView()->RequestFocus();
}

void ViewsWindow::refocus() {
  if (!window_ || !top_ui_view_) return;
  if (!focus_content_) {
    focusAddress();
    return;
  }
  // The view still counts as focused, so focus has to leave it first.
  top_ui_view_->RequestFocus();
  focusContent();
}

void ViewsWindow::focusAddress() {
  focus_content_ = false;
  if ((fullscreen_ || page_fullscreen_) && !peek_chrome_) {
    peek_chrome_ = true;
    updateFullscreenChrome();
  }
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
  BrowserTab* tab = BrowserTabs::instance()->activeTab();
  if (!tab || !tab->browser() || !top_ui_view_) return;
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
  BrowserTabs::instance()->stopFind();
  // Ending a search clears the page's selection and with it the caret of the
  // field the user was in, which then looks focused but ignores typing.
  BrowserTab* tab = BrowserTabs::instance()->activeTab();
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
          ui->ExecuteJavaScript(
              "window.thbState&&thbState(" +
              QString::fromUtf8(QJsonDocument(stateJson(full))
                                    .toJson(QJsonDocument::Compact)) +
              ")");
        };
        push(top_ui_, false);
        push(sidebar_ui_, false);
        if (!overlay_type_.isEmpty()) push(overlay_ui_, true);
      },
      Qt::QueuedConnection);
}

void ViewsWindow::copyText(const QString& text) {
  // Qt GUI is not linked, so the clipboard is reached through a chrome page.
  if (top_ui_) top_ui_->CopyText(text);
}

void ViewsWindow::buildUi() {
  window_->SetTitle("thuthi-browser");
  window_->SetBackgroundColor(CefColorSetARGB(255, 208, 211, 215));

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
  right_column_->SetBackgroundColor(CefColorSetARGB(255, 243, 243, 243));
  CefBoxLayoutSettings right_settings{};
  right_settings.horizontal = 0;
  right_settings.between_child_spacing = 0;
  right_settings.inside_border_horizontal_spacing = 0;
  right_settings.inside_border_vertical_spacing = 0;
  right_layout_ = right_column_->SetToBoxLayout(right_settings);

  content_ = CefPanel::CreatePanel(nullptr);
  content_->SetToFillLayout();
  content_->SetBackgroundColor(CefColorSetARGB(255, 255, 255, 255));
  right_column_->AddChildView(content_);
  right_layout_->SetFlexForView(content_, 1);

  window_->AddChildView(right_column_);
  root_layout_->SetFlexForView(right_column_, 1);

  applyLayout();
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
  tabs_on_left_ = BrowserTabs::instance()->tabsPosition() == "left";
  const ChromePart desired =
      tabs_on_left_ ? ChromePart::kToolbar : ChromePart::kTop;

  if (top_ui_view_ && (!has_top_part_ || top_part_ != desired)) {
    closeChromeView(top_ui_, top_ui_view_);
    has_top_part_ = false;
  }
  if (!top_ui_view_) {
    top_ui_ = new ChromeUiView(desired);
    top_ui_->setFindBarVisible(find_open_);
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
      sidebar_ui_ = new ChromeUiView(ChromePart::kSidebar);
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
  for (BrowserTab* tab : BrowserTabs::instance()->tabList()) {
    // Agent tabs stay visible underneath the active one: a hidden view drops
    // mouse input and stops producing frames.
    if (tab->browserView() && !tab->isActive()) {
      tab->browserView()->SetVisible(tab->isAgent());
    }
  }
}

void ViewsWindow::updateContent() {
  if (!content_) return;
  BrowserTabs* tabs = BrowserTabs::instance();
  const QList<BrowserTab*>& list = tabs->tabList();

  BrowserTab* active = tabs->activeTab();
  CefRefPtr<CefView> active_view =
      active ? CefRefPtr<CefView>(active->browserView()) : nullptr;
  const bool switched =
      active_view && !(shown_view_ && shown_view_->IsSame(active_view));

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
      // Underneath the others: reordering the active view would blur it.
      content_->AddChildViewAt(view, 0);
      content_views_.append(view);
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
      content_->RemoveChildView(existing);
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

namespace {

QString uiStatePath() {
  return ProfileDir() + "/thuthi-ui.json";
}

}  // namespace

void ViewsWindow::loadUiState() {
  QFile file(uiStatePath());
  // The first start has no file yet and gets the defaults below.
  const QJsonObject root =
      file.open(QIODevice::ReadOnly)
          ? QJsonDocument::fromJson(file.readAll()).object()
          : QJsonObject();
  favorites_.clear();
  for (const QJsonValue& v : root.value("favorites").toArray()) {
    const QJsonObject o = v.toObject();
    FavoriteItem item;
    item.title = o.value("title").toString();
    item.url = o.value("url").toString();
    item.favicon = o.value("favicon").toString();
    if (!item.url.isEmpty()) favorites_.append(item);
  }
  history_.clear();
  for (const QJsonValue& v : root.value("history").toArray()) {
    const QJsonObject o = v.toObject();
    HistoryItem item;
    item.title = o.value("title").toString();
    item.url = o.value("url").toString();
    item.time = static_cast<qint64>(o.value("time").toDouble());
    if (!item.url.isEmpty()) history_.append(item);
  }
  workspaces_.clear();
  next_workspace_id_ = 1;
  for (const QJsonValue& v : root.value("workspaces").toArray()) {
    const QJsonObject o = v.toObject();
    WorkspaceItem ws;
    ws.id = o.value("id").toInt();
    ws.name = o.value("name").toString();
    for (const QJsonValue& u : o.value("urls").toArray()) {
      ws.urls.append(u.toString());
    }
    if (ws.id >= 1) {
      workspaces_.append(ws);
      next_workspace_id_ = std::max(next_workspace_id_, ws.id + 1);
    }
  }
  const QJsonObject settings = root.value("settings").toObject();
  const QString engine = settings.value("searchEngine").toString();
  if (engine == "bing" || engine == "google" || engine == "naver") {
    search_engine_ = engine;
  }
  new_tab_blank_ = settings.value("newTabBlank").toBool(false);
  restore_tabs_ = settings.value("restoreTabs").toBool(true);
  parallel_browser_ = settings.value("parallelBrowser").toBool(false);
  sleep_tabs_ = settings.value("sleepTabs").toBool(false);
  applySleepTabs();
  block_popups_ = settings.value("blockPopups").toBool(false);
  applyBlockPopups();
  // For one run only; the saved choice stays as it is.
  const bool bridge = qEnvironmentVariableIsSet("CB_PARALLEL_BROWSER")
                          ? qEnvironmentVariableIntValue("CB_PARALLEL_BROWSER")
                          : parallel_browser_;
  PbBridge::instance()->setEnabled(bridge);

  session_ = root.value("session").toObject();
  const QJsonObject win = root.value("window").toObject();
  window_width_ = std::clamp(win.value("width").toInt(1200), 480, 7680);
  window_height_ = std::clamp(win.value("height").toInt(800), 320, 4320);
  window_maximized_ = win.value("maximized").toBool(false);
  // An explicit --tabs= or CB_TABS_POSITION wins over the saved position.
  if (!BrowserTabs::instance()->tabsPositionForced()) {
    BrowserTabs::instance()->setTabsPosition(
        root.value("tabsPosition").toString("top"));
  }
}

void ViewsWindow::restoreSession() {
  if (!restore_tabs_) return;
  BrowserTabs* tabs = BrowserTabs::instance();
  QHash<int, int> group_ids;  // saved id -> new id
  for (const QJsonValue& v : session_.value("groups").toArray()) {
    const QJsonObject g = v.toObject();
    group_ids.insert(g.value("id").toInt(),
                     tabs->restoreGroup(g.value("title").toString(),
                                        g.value("color").toString(),
                                        g.value("collapsed").toBool()));
  }
  const QJsonArray saved = session_.value("tabs").toArray();
  const int active = session_.value("active").toInt(0);
  int active_id = 0;
  for (int i = 0; i < saved.size(); ++i) {
    const QJsonObject t = saved.at(i).toObject();
    const int id = tabs->restoreTab(
        t.value("url").toString(), t.value("title").toString(),
        t.value("favicon").toString(),
        group_ids.value(t.value("groupId").toInt(), 0));
    if (i == active) active_id = id;
  }
  tabs->finishRestore(active_id);
  session_ = QJsonObject();
}

void ViewsWindow::saveUiState() {
  if (!shutting_down_ && window_) save_timer_.start();
}

void ViewsWindow::writeUiState() {
  if (shutting_down_) return;
  save_timer_.stop();
  QDir().mkpath(ProfileDir());
  QJsonObject root;
  QJsonArray favs;
  for (const FavoriteItem& f : favorites_) {
    QJsonObject o;
    o["title"] = f.title;
    o["url"] = f.url;
    o["favicon"] = f.favicon;
    favs.append(o);
  }
  root["favorites"] = favs;
  QJsonArray hist;
  for (const HistoryItem& h : history_) {
    QJsonObject o;
    o["title"] = h.title;
    o["url"] = h.url;
    o["time"] = static_cast<double>(h.time);
    hist.append(o);
  }
  root["history"] = hist;
  QJsonArray wss;
  for (const WorkspaceItem& ws : workspaces_) {
    QJsonObject o;
    o["id"] = ws.id;
    o["name"] = ws.name;
    QJsonArray urls;
    for (const QString& u : ws.urls) urls.append(u);
    o["urls"] = urls;
    wss.append(o);
  }
  root["workspaces"] = wss;
  QJsonObject settings;
  settings["searchEngine"] = search_engine_;
  settings["newTabBlank"] = new_tab_blank_;
  settings["restoreTabs"] = restore_tabs_;
  settings["parallelBrowser"] = parallel_browser_;
  settings["sleepTabs"] = sleep_tabs_;
  settings["blockPopups"] = block_popups_;
  root["settings"] = settings;

  BrowserTabs* tabs = BrowserTabs::instance();
  QJsonArray session_tabs;
  int active_index = 0;
  for (BrowserTab* tab : tabs->tabList()) {
    if (tab->isAgent() || tab->url().isEmpty()) continue;
    if (tab->isActive()) active_index = session_tabs.size();
    QJsonObject t;
    t["url"] = tab->url();
    t["title"] = tab->title();
    t["favicon"] = tab->faviconUrl();
    t["groupId"] = tab->groupId();
    session_tabs.append(t);
  }
  QJsonArray session_groups;
  for (const TabGroup& group : tabs->groupList()) {
    QJsonObject g;
    g["id"] = group.id;
    g["title"] = group.title;
    g["color"] = group.color;
    g["collapsed"] = group.collapsed;
    session_groups.append(g);
  }
  QJsonObject session;
  session["tabs"] = session_tabs;
  session["groups"] = session_groups;
  session["active"] = active_index;
  root["session"] = session;
  root["tabsPosition"] = tabs->tabsPosition();
  QJsonObject win;
  win["width"] = window_width_;
  win["height"] = window_height_;
  win["maximized"] = window_maximized_;
  root["window"] = win;

  QSaveFile file(uiStatePath());
  if (!file.open(QIODevice::WriteOnly)) return;
  file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
  file.commit();
}

void ViewsWindow::recordHistory(const QString& url, const QString& title) {
  if (url.isEmpty() || isInternalUiUrl(url)) return;
  QString t = title.trimmed();
  if (t.isEmpty()) t = url;
  if (!history_.isEmpty() && history_.first().url == url) {
    if (history_.first().title != t) {
      history_.first().title = t;
      saveUiState();
    }
    return;
  }
  HistoryItem item;
  item.url = url;
  item.title = t;
  item.time = QDateTime::currentMSecsSinceEpoch();
  history_.prepend(item);
  while (history_.size() > 300) history_.removeLast();
  saveUiState();
}

void ViewsWindow::toggleFavoriteForUrl(const QString& url, const QString& title,
                                       const QString& favicon) {
  if (url.isEmpty() || url == "about:blank" || url.startsWith("thb://chrome/newtab")) {
    return;
  }
  for (int i = 0; i < favorites_.size(); ++i) {
    if (favorites_.at(i).url == url) {
      favorites_.removeAt(i);
      saveUiState();
      return;
    }
  }
  FavoriteItem item;
  item.url = url;
  item.title = title.trimmed().isEmpty() ? url : title.trimmed();
  item.favicon = favicon;
  favorites_.prepend(item);
  saveUiState();
}

void ViewsWindow::applySleepTabs() {
  bool set = false;
  const int ms = qEnvironmentVariableIntValue("CB_TAB_DISCARD_MS", &set);
  BrowserTabs::instance()->setDiscardDelay(set          ? ms
                                           : sleep_tabs_ ? 10 * 60 * 1000
                                                         : 0);
}

void ViewsWindow::applyBlockPopups() {
  BrowserTabs::instance()->setBlockPopups(block_popups_);
  // Chromium has its own blocker, on by default, that acts before we are asked.
  CefRequestContext::GetGlobalContext()->SetContentSetting(
      "", "", CEF_CONTENT_SETTING_TYPE_POPUPS,
      block_popups_ ? CEF_CONTENT_SETTING_VALUE_BLOCK
                    : CEF_CONTENT_SETTING_VALUE_ALLOW);
}

void ViewsWindow::removeFavorite(const QString& url) {
  for (int i = favorites_.size() - 1; i >= 0; --i) {
    if (favorites_.at(i).url == url) {
      favorites_.removeAt(i);
      saveUiState();
      return;
    }
  }
}

namespace {
const CefRect kOverlayFolded(0, 0, 1, 1);
}

void ViewsWindow::ensureOverlay() {
  if (!window_ || shutting_down_) return;
  if (overlay_controller_) return;
  overlay_ui_ = new ChromeUiView(ChromePart::kTop, "thb://chrome/popup.html");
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
  // The view that should have it may still count as focused, in which case
  // asking for it does nothing. So focus takes the way over the other one.
  BrowserTab* tab = BrowserTabs::instance()->activeTab();
  CefRefPtr<CefBrowserView> page = tab ? tab->browserView() : nullptr;
  if (!top_ui_view_ || !page) return;
  if (focus_content_) {
    top_ui_view_->RequestFocus();
    page->RequestFocus();
  } else {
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
  ensureOverlay();
  if (!overlay_controller_) return;

  overlay_type_ = type;
  overlay_params_ = params;
  overlay_passive_ = passive;
  BrowserTab* tab = BrowserTabs::instance()->activeTab();
  overlay_keeps_focus_ =
      passive || (type == "prompt" && tab && !tab->prompts().isEmpty() &&
                  tab->prompts().first().kind == "permission");
  overlay_focused_ = false;
  overlay_opened_.start();
  overlay_w_ = panelWidth(type);

  const CefSize win = window_->GetSize();
  const int frame = std::max(0, frame_);
  const int chrome_bottom =
      frame + kToolbarHeight + (tabs_on_left_ ? 0 : kTabStripHeight);
  // Menus open where they were asked for; panels share one spot under the
  // toolbar, whichever way they were opened.
  overlay_x_ = win.width - frame - overlay_w_ - 8;
  overlay_y_ = chrome_bottom + 2;
  if (type == "tab" || type == "group" || type == "pageinfo") {
    overlay_x_ = frame + paramInt(params, "x", overlay_x_ - frame);
    overlay_y_ = frame + paramInt(params, "y", overlay_y_ - frame);
  } else if (type == "prompt") {
    overlay_x_ = frame + 8 + (tabs_on_left_ ? 224 : 0);
  } else if (type == "fullscreen") {
    overlay_x_ = (win.width - overlay_w_) / 2;
    overlay_y_ = 24;
  }
  overlay_x_ = std::clamp(overlay_x_, 4,
                          std::max(4, win.width - overlay_w_ - 4));

  if (!passive) {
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
  notifyUi();
}

void ViewsWindow::sendOverlayOpen() {
  if (!overlay_ready_ || !overlay_ui_ || overlay_type_.isEmpty()) return;
  QJsonObject open = overlay_params_;
  open["type"] = overlay_type_;
  open["maxHeight"] =
      std::max(120, window_->GetSize().height - overlay_y_ - 12);
  open["state"] = stateJson(true);
  overlay_ui_->ExecuteJavaScript(
      "window.thbOpen&&thbOpen(" +
      QString::fromUtf8(QJsonDocument(open).toJson(QJsonDocument::Compact)) +
      ")");
}

void ViewsWindow::placeOverlay(int height) {
  if (!overlay_controller_ || overlay_type_.isEmpty()) return;
  const CefSize win = window_->GetSize();
  height = std::clamp(height, 32, std::max(32, win.height - 8));
  const int y = std::max(4, std::min(overlay_y_, win.height - height - 4));
  overlay_controller_->SetBounds(CefRect(
      overlay_x_ - kOverlayMargin, y - kOverlayMargin,
      overlay_w_ + 2 * kOverlayMargin, height + 2 * kOverlayMargin));
  if (overlay_shown_) return;
  overlay_shown_ = true;
  if (overlay_passive_) {
    const QString type = overlay_type_;
    QTimer::singleShot(type == "fullscreen" ? 3000 : 5000, this,
                       [this, type]() {
                         if (overlay_passive_ && overlay_type_ == type) {
                           closeOverlay();
                         }
                       });
  }
}

void ViewsWindow::closeOverlay() {
  if (overlay_type_.isEmpty()) return;
  const bool had_keys = !overlay_passive_;
  const bool had_focus =
      overlay_focused_ || (had_keys && !overlay_keeps_focus_);
  overlay_type_.clear();
  if (had_keys) {
    setOverlayKeys(false, false);
    registerAccelerators();
  }
  overlay_params_ = QJsonObject();
  overlay_passive_ = false;
  overlay_shown_ = false;
  if (overlay_controller_) overlay_controller_->SetBounds(kOverlayFolded);
  if (had_focus) returnFocus();
  if (overlay_ui_) {
    overlay_ui_->ExecuteJavaScript("window.thbOpen&&thbOpen({type:''})");
  }
  updateDragRegions();
  notifyUi();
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
  BrowserTab* tab = BrowserTabs::instance()->activeTab();
  const bool pending = tab && !tab->prompts().isEmpty();
  if (pending) {
    if (overlay_type_ == "prompt") closeOverlay();
    showOverlay("prompt", QJsonObject());
  } else if (overlay_type_ == "prompt") {
    closeOverlay();
    if (focus_content_) focusContent();
  }
}

QJsonObject ViewsWindow::stateJson(bool full) const {
  BrowserTabs* tabs = BrowserTabs::instance();
  BrowserTab* active = tabs->activeTab();
  const QString active_url = active ? active->url() : QString();
  bool bookmarked = false;
  for (const FavoriteItem& f : favorites_) {
    if (f.url == active_url) {
      bookmarked = true;
      break;
    }
  }

  QJsonArray tab_array;
  for (BrowserTab* tab : tabs->tabList()) {
    QJsonObject t;
    QString title = tab->title();
    if (title.isEmpty()) {
      title = tab->url() == kNewTabUrl ? "새 탭" : tab->url();
      if (title.isEmpty()) title = "새 탭";
    }
    t["id"] = tab->id();
    t["title"] = title;
    t["url"] = tab->url();
    t["favicon"] = tab->faviconUrl();
    t["active"] = tab->isActive();
    t["loading"] = tab->loading();
    t["discarded"] = tab->discarded();
    t["groupId"] = tab->groupId();
    t["agent"] = tab->isAgent();
    tab_array.append(t);
  }
  QJsonArray group_array;
  for (const TabGroup& group : tabs->groupList()) {
    QJsonObject g;
    g["id"] = group.id;
    g["title"] = group.title;
    g["color"] = group.color;
    g["collapsed"] = group.collapsed;
    group_array.append(g);
  }
  QJsonArray agent_array;
  for (const AgentSession& session : tabs->agentSessions()) {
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
  QJsonArray fav_array;
  for (const FavoriteItem& f : favorites_) {
    QJsonObject o;
    o["title"] = f.title;
    o["url"] = f.url;
    o["favicon"] = f.favicon;
    fav_array.append(o);
  }
  QJsonArray hist_array;
  for (const HistoryItem& h : history_) {
    if (!full) break;
    QJsonObject o;
    o["title"] = h.title;
    o["url"] = h.url;
    o["time"] = static_cast<double>(h.time);
    hist_array.append(o);
  }
  QJsonArray ws_array;
  for (const WorkspaceItem& ws : workspaces_) {
    QJsonObject o;
    o["id"] = ws.id;
    o["name"] = ws.name;
    QJsonArray urls;
    for (const QString& u : ws.urls) urls.append(u);
    o["urls"] = urls;
    ws_array.append(o);
  }
  QJsonArray dl_array;
  for (const DownloadEntry& d : tabs->downloadList()) {
    QJsonObject o;
    o["id"] = static_cast<double>(d.id);
    o["name"] = d.name;
    o["path"] = d.path;
    o["state"] = d.state;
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

  QJsonObject settings;
  settings["searchEngine"] = search_engine_;
  settings["newTabBlank"] = new_tab_blank_;
  settings["restoreTabs"] = restore_tabs_;
  settings["parallelBrowser"] = parallel_browser_;
  settings["sleepTabs"] = sleep_tabs_;
  settings["blockPopups"] = block_popups_;

  settings["parallelBrowserState"] = PbBridge::instance()->state();
  settings["parallelBrowserHolder"] = PbBridge::instance()->holder();

  QJsonObject state;
  state["ok"] = true;
  state["tabs"] = tab_array;
  state["groups"] = group_array;
  state["agents"] = agent_array;
  state["activeId"] = tabs->activeTabId();
  state["addressFocus"] = !focus_content_;
  state["layout"] = tabs->tabsPosition();
  state["canGoBack"] = tabs->canGoBack();
  state["canGoForward"] = tabs->canGoForward();
  state["loading"] = tabs->activeLoading();
  state["window"] = window_obj;
  state["favorites"] = fav_array;
  state["history"] = hist_array;
  state["workspaces"] = ws_array;
  state["downloads"] = dl_array;
  state["settings"] = settings;
  state["bookmarked"] = bookmarked;
  state["zoomPercent"] = zoom_percent;
  state["overlay"] = overlay_passive_ ? QString() : overlay_type_;
  if (active && !active->prompts().isEmpty()) {
    const TabPrompt& prompt = active->prompts().first();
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
  BrowserTabs* tabs = BrowserTabs::instance();
  QJsonObject reply;
  reply["ok"] = true;

  if (op == "activate") {
    const int id = paramInt(params, "id");
    if (id == tabs->activeTabId()) {
      focusContent();
    } else {
      tabs->setActiveById(id);
      updateContent();
    }
  } else if (op == "close") {
    tabs->closeTabById(paramInt(params, "id"));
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
    tabs->navigate(ResolveAddressInput(raw, search_engine_));
    focusContent();
  } else if (op == "back") {
    tabs->goBack();
    focusContent();
  } else if (op == "forward") {
    tabs->goForward();
    focusContent();
  } else if (op == "reload") {
    const int id = paramInt(params, "id", tabs->activeTabId());
    tabs->reloadTab(id, paramBool(params, "hard"));
    if (id == tabs->activeTabId()) focusContent();
  } else if (op == "stop") {
    tabs->stop();
  } else if (op == "setLayout") {
    const QString layout = paramString(params, "layout").toLower();
    if (!tabs->setTabsPosition(layout)) return errorReply("layout must be top or left");
  } else if (op == "toggleLayout") {
    tabs->setTabsPosition(tabs->tabsPosition() == "left" ? "top" : "left");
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
    tabs->requestAgentControl(paramString(params, "id"), user);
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
  } else if (op == "printPdf") {
    BrowserTab* tab = tabs->activeTab();
    CefRefPtr<CefBrowser> browser = tab ? tab->browser() : nullptr;
    if (!browser) return errorReply("인쇄할 페이지가 없습니다");
    QString raw = tab->title().trimmed();
    if (raw.isEmpty()) raw = QUrl(tab->url()).host();
    if (raw.isEmpty()) raw = "page";
    QString safe;
    for (const QChar c : raw) {
      if (c.isLetterOrNumber() || c == ' ' || c == '-' || c == '_') {
        safe.append(c);
      } else {
        safe.append('_');
      }
    }
    safe = safe.trimmed();
    while (safe.contains("  ")) safe.replace("  ", " ");
    if (safe.isEmpty()) safe = "page";
    if (safe.size() > 80) safe = safe.left(80);
    const QString dir_path = DownloadsDir();
    QString candidate = QDir(dir_path).filePath(safe + ".pdf");
    int n = 1;
    while (QFileInfo::exists(candidate)) {
      candidate = QDir(dir_path).filePath(
          QStringLiteral("%1 (%2).pdf").arg(safe).arg(n++));
    }
    static qint64 next_pdf_id = -1;
    const qint64 id = next_pdf_id--;
    const QString file_name = QFileInfo(candidate).fileName();
    tabs->updateDownload(id, file_name, candidate, "in_progress", 0, 0);
    CefPdfPrintSettings settings;
    settings.print_background = true;
    browser->GetHost()->PrintToPDF(
        candidate.toStdString(), settings,
        new PdfPrintCallback(tabs, id, file_name, candidate));
    reply["path"] = candidate;
  } else if (op == "openSettings") {
    tabs->createTab(kSettingsUrl);
    reply["id"] = tabs->activeTabId();
  } else if (op == "openOverlay") {
    const QString type = paramString(params, "type");
    if (paramBool(params, "toggle") && overlay_type_ == type &&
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
    closeOverlay();
    if (!paramBool(params, "keepFocus")) focusContent();
  } else if (op == "answerPrompt") {
    if (BrowserTab* tab = tabs->activeTab()) {
      tab->answerPrompt(paramInt(params, "id"), paramBool(params, "ok"),
                        paramString(params, "user"),
                        paramString(params, "password"));
    }
  } else if (op == "openDownload" || op == "showDownload") {
    for (const DownloadEntry& d : tabs->downloadList()) {
      if (d.id != paramString(params, "id").toLongLong()) continue;
      if (d.state != "completed" || !QFileInfo::exists(d.path)) {
        return errorReply("파일을 찾을 수 없습니다");
      }
      OpenInDesktop(d.path, op == "showDownload");
      break;
    }
  } else if (op == "cancelDownload") {
    tabs->cancelDownload(paramString(params, "id").toLongLong());
  } else if (op == "clearDownloads") {
    tabs->clearFinishedDownloads();
  } else if (op == "toggleFavorite") {
    BrowserTab* tab = tabs->activeTab();
    if (tab) {
      toggleFavoriteForUrl(tab->url(), tab->title(), tab->faviconUrl());
      reply["bookmarked"] = [&]() {
        for (const FavoriteItem& f : favorites_) {
          if (f.url == tab->url()) return true;
        }
        return false;
      }();
      if (overlay_type_.isEmpty()) focusContent();
    }
  } else if (op == "removeFavorite") {
    removeFavorite(paramString(params, "url"));
  } else if (op == "clearHistory") {
    history_.clear();
    saveUiState();
  } else if (op == "removeHistory") {
    const QString url = paramString(params, "url");
    const qint64 when = paramString(params, "time").toLongLong();
    for (int i = history_.size() - 1; i >= 0; --i) {
      if (history_.at(i).url == url &&
          (when == 0 || history_.at(i).time == when)) {
        history_.removeAt(i);
        break;
      }
    }
    saveUiState();
  } else if (op == "saveWorkspace") {
    WorkspaceItem ws;
    ws.id = next_workspace_id_++;
    ws.name = paramString(params, "name").trimmed();
    if (ws.name.isEmpty()) ws.name = QStringLiteral("작업 공간 %1").arg(ws.id);
    for (BrowserTab* tab : tabs->tabList()) {
      if (!tab->url().isEmpty() && !isInternalUiUrl(tab->url())) {
        ws.urls.append(tab->url());
      }
    }
    if (ws.urls.isEmpty()) return errorReply("저장할 탭이 없습니다");
    workspaces_.append(ws);
    saveUiState();
    reply["id"] = ws.id;
  } else if (op == "openWorkspace") {
    const int id = paramInt(params, "id");
    for (const WorkspaceItem& ws : workspaces_) {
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
    const int id = paramInt(params, "id");
    for (int i = workspaces_.size() - 1; i >= 0; --i) {
      if (workspaces_.at(i).id == id) workspaces_.removeAt(i);
    }
    saveUiState();
  } else if (op == "setSetting") {
    const QString key = paramString(params, "key");
    const QString value = paramString(params, "value");
    if (key == "searchEngine") {
      if (value != "bing" && value != "google" && value != "naver") {
        return errorReply("invalid search engine");
      }
      search_engine_ = value;
      saveUiState();
    } else if (key == "newTabBlank") {
      new_tab_blank_ = paramBool(params, "value");
      saveUiState();
    } else if (key == "restoreTabs") {
      restore_tabs_ = paramBool(params, "value");
      saveUiState();
    } else if (key == "parallelBrowser") {
      parallel_browser_ = paramBool(params, "value");
      PbBridge::instance()->setEnabled(parallel_browser_);
      saveUiState();
    } else if (key == "sleepTabs") {
      sleep_tabs_ = paramBool(params, "value");
      applySleepTabs();
      saveUiState();
    } else if (key == "blockPopups") {
      block_popups_ = paramBool(params, "value");
      applyBlockPopups();
      saveUiState();
    } else {
      return errorReply("unknown setting");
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
  } else {
    return errorReply("unknown action: " + op);
  }
  notifyUi();
  return reply;
}

QJsonObject ViewsWindow::handleChromeApi(const QString& path,
                                         const QJsonObject& params) {
  if (path == "/api/state") {
    return stateJson(paramBool(params, "full"));
  }
  if (path == "/api/action") {
    return handleChromeAction(params);
  }
  return errorReply("unknown api");
}

void ViewsWindow::OnWindowDestroyed(CefRefPtr<CefWindow> window) {
  SetRelaunchHandler(nullptr);
  ClearChromeApiHandler();
  overlay_controller_ = nullptr;
  overlay_ui_ = nullptr;
  overlay_view_ = nullptr;
  top_ui_ = nullptr;
  top_ui_view_ = nullptr;
  sidebar_ui_ = nullptr;
  sidebar_ui_view_ = nullptr;
  has_top_part_ = false;
  window_ = nullptr;
  shown_view_ = nullptr;
  content_views_.clear();
  right_column_ = nullptr;
  content_ = nullptr;
  root_layout_ = nullptr;
  right_layout_ = nullptr;
  BrowserTabs::instance()->setParentHandle(0);
  QuitApp();
}
