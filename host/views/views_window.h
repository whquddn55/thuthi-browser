#pragma once

#include <QElapsedTimer>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <atomic>

#include "chrome_ui.h"
#include "include/cef_browser.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_overlay_controller.h"
#include "include/views/cef_panel.h"
#include "include/views/cef_window.h"
#include "include/views/cef_window_delegate.h"

// Native CEF Views window: its chrome (tab strip, toolbar, vertical tabs) is
// HTML/CSS rendered in CefBrowserViews (thb://chrome), so it can match Edge's
// rounded, light UI. Each content tab is a CefBrowserView in |content_|.
class ViewsWindow : public QObject, public CefWindowDelegate {
  Q_OBJECT

 public:
  explicit ViewsWindow(QObject* parent = nullptr);
  ~ViewsWindow() override;

  void Create(const QStringList& initialUrls);
  // The browser was started again while running.
  void onRelaunch(const QStringList& urls);

  // CefWindowDelegate
  void OnWindowCreated(CefRefPtr<CefWindow> window) override;
  void OnWindowDestroyed(CefRefPtr<CefWindow> window) override;
  bool CanClose(CefRefPtr<CefWindow> window) override;
  bool OnAccelerator(CefRefPtr<CefWindow> window, int command_id) override;
  void OnWindowBoundsChanged(CefRefPtr<CefWindow> window,
                             const CefRect& new_bounds) override;
  // The HTML chrome draws the title bar. CEF keeps edge resizing and the
  // window manager's move/snap behaviour for frameless windows.
  bool IsFrameless(CefRefPtr<CefWindow> window) override { return true; }
  bool GetLinuxWindowProperties(CefRefPtr<CefWindow> window,
                                CefLinuxWindowProperties& properties) override;
  cef_runtime_style_t GetWindowRuntimeStyle() override {
    return CEF_RUNTIME_STYLE_ALLOY;
  }
  CefSize GetMinimumSize(CefRefPtr<CefView> view) override {
    return CefSize(480, 320);
  }
  CefRect GetInitialBounds(CefRefPtr<CefWindow> window) override {
    return CefRect(0, 0, window_width_, window_height_);
  }

 private:
  struct FavoriteItem {
    QString title;
    QString url;
    QString favicon;
  };
  struct HistoryItem {
    QString title;
    QString url;
    qint64 time = 0;
  };
  struct WorkspaceItem {
    int id = 0;
    QString name;
    QStringList urls;
  };

  void buildUi();
  void loadUiState();
  void saveUiState();   // debounced
  void writeUiState();
  void restoreSession();
  void recordHistory(const QString& url, const QString& title);
  void toggleFavoriteForUrl(const QString& url, const QString& title,
                            const QString& favicon);
  void applySleepTabs();
  void applyBlockPopups();
  void removeFavorite(const QString& url);

  // Keyboard shortcuts are window accelerators, so they work wherever focus is.
  void registerAccelerators();
  void runShortcut(const QString& name);
  void openNewTab();
  void focusContent();
  void focusAddress();
  // Puts focus back after a page lost it to a crash.
  void refocus();
  void openFind();
  void closeFind();

  // One overlay page is kept loaded and hidden so menus open immediately.
  void ensureOverlay();
  void returnFocus();
  void destroyOverlay();
  void showOverlay(const QString& type, const QJsonObject& params,
                   bool passive = false);
  void sendOverlayOpen();
  void placeOverlay(int height);
  void closeOverlay();
  void setOverlayKeys(bool navigation, bool escape);
  void syncPrompt();

  void setFullscreen(bool fullscreen);
  void updateFullscreenChrome();
  void updateFrame();
  void updateDragRegions();
  void setChromeRowHeight();
  void notifyUi();
  void copyText(const QString& text);
  void scheduleApplyLayout();
  void applyLayout();
  void closeChromeView(CefRefPtr<ChromeUiView>& ui,
                       CefRefPtr<CefBrowserView>& view);
  void scheduleUpdateContent();
  void updateContent();
  void hideInactiveTabs();
  // |full| adds the lists only panels need (history, workspaces).
  QJsonObject stateJson(bool full) const;
  QJsonObject handleChromeApi(const QString& path, const QJsonObject& params);
  QJsonObject handleChromeAction(const QJsonObject& params);

  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefPanel> right_column_;
  CefRefPtr<CefPanel> content_;
  CefRefPtr<CefBoxLayout> root_layout_;
  CefRefPtr<CefBoxLayout> right_layout_;

  // HTML chrome views: top strip+toolbar (top mode), or toolbar + sidebar
  // (vertical tabs mode). Views are rebuilt when layout changes.
  CefRefPtr<ChromeUiView> top_ui_;
  CefRefPtr<CefBrowserView> top_ui_view_;
  ChromePart top_part_ = ChromePart::kTop;
  bool has_top_part_ = false;
  CefRefPtr<ChromeUiView> sidebar_ui_;
  CefRefPtr<CefBrowserView> sidebar_ui_view_;

  CefRefPtr<ChromeUiView> overlay_ui_;
  CefRefPtr<CefBrowserView> overlay_view_;
  CefRefPtr<CefOverlayController> overlay_controller_;
  QString overlay_type_;         // empty while no menu or panel is shown
  QJsonObject overlay_params_;
  bool overlay_ready_ = false;   // the page can receive thbOpen()
  bool overlay_shown_ = false;
  bool overlay_passive_ = false; // opened by the browser, not by the user
  bool overlay_focused_ = false;  // the user clicked into it
  bool overlay_keeps_focus_ = false;  // the page is still being typed into
  QElapsedTimer overlay_opened_;
  int overlay_x_ = 0;
  int overlay_y_ = 0;
  int overlay_w_ = 0;

  bool focus_content_ = true;    // where focus belongs once a tab is ready
  bool find_open_ = false;
  bool fullscreen_ = false;       // F11
  bool page_fullscreen_ = false;  // Element.requestFullscreen()
  bool peek_chrome_ = false;      // chrome shown on demand in fullscreen
  bool notify_queued_ = false;
  bool shutting_down_ = false;
  int frame_ = -1;
  int window_width_ = 1200;
  int window_height_ = 800;
  bool window_maximized_ = false;

  QList<FavoriteItem> favorites_;
  QList<HistoryItem> history_;
  QList<WorkspaceItem> workspaces_;
  int next_workspace_id_ = 1;
  QString search_engine_ = "bing";
  bool new_tab_blank_ = false;
  bool parallel_browser_ = false;
  bool restore_tabs_ = true;
  bool sleep_tabs_ = false;
  bool block_popups_ = false;
  QJsonObject session_;
  QTimer save_timer_;

  CefRefPtr<CefView> shown_view_;
  QList<CefRefPtr<CefView>> content_views_;
  QStringList initial_urls_;
  bool update_content_queued_ = false;
  bool apply_layout_queued_ = false;
  bool tabs_on_left_ = false;

  // QObject owns lifetime; CEF only holds a non-owning reference.
  void AddRef() const override { ref_count_.fetch_add(1); }
  bool Release() const override {
    ref_count_.fetch_sub(1);
    return false;
  }
  bool HasOneRef() const override { return ref_count_.load() == 1; }
  bool HasAtLeastOneRef() const override { return ref_count_.load() >= 1; }
  mutable std::atomic<int> ref_count_{0};
};
