#pragma once

#include <QElapsedTimer>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <atomic>
#include <functional>

#include "browser_import.h"
#include "chrome_ui.h"
#include "link_address.h"
#include "page_files.h"
#include "search_suggestions.h"
#include "include/cef_browser.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_overlay_controller.h"
#include "include/views/cef_panel.h"
#include "include/views/cef_window.h"
#include "include/views/cef_window_delegate.h"

class BrowserTab;
class BrowserTabs;

struct WindowOptions {
  bool is_private = false;
  QStringList urls;
  QJsonObject session;  // see UserData::savedWindows()
  int take_tab = 0;     // a tab of another window to move into this one
  bool has_place = false;  // open it at |place|
  CefPoint place;
};

// Native CEF Views window: its chrome (tab strip, toolbar, vertical tabs) is
// HTML/CSS rendered in CefBrowserViews (thb://chrome), so it can match Edge's
// rounded, light UI. Each content tab is a CefBrowserView in |content_|.
class ViewsWindow : public QObject, public CefWindowDelegate {
  Q_OBJECT

 public:
  // The windows of the last run, or a new one, and |urls| in the last of them.
  static void start(const QStringList& urls, bool is_private,
                    bool restore_tabs);
  static void open(const WindowOptions& options);
  static void showFromPhone(const QString& url, const QString& title);
  // The browser was started again while running.
  static void relaunch(const QStringList& urls, bool new_window,
                       bool is_private);
  // Closes every window and with the last one the browser.
  static void quit();
  // Of the menu bar on macOS: does what the shortcut |name| does.
  static void shortcut(const QString& name);
  // What a page of ours asks for, by the browser it runs in.
  static QJsonObject answer(int browser_id, const QString& path,
                            const QJsonObject& params);

  // CefWindowDelegate
  void OnWindowCreated(CefRefPtr<CefWindow> window) override;
  void OnWindowDestroyed(CefRefPtr<CefWindow> window) override;
  bool CanClose(CefRefPtr<CefWindow> window) override;
  bool OnAccelerator(CefRefPtr<CefWindow> window, int command_id) override;
  void OnWindowActivationChanged(CefRefPtr<CefWindow> window,
                                 bool active) override;
  void OnThemeChanged(CefRefPtr<CefView> view) override;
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
  explicit ViewsWindow(const WindowOptions& options);
  ~ViewsWindow() override;
  void buildUi();
  void placeWindow();
  static bool onScreen(const CefRect& bounds);
  // Everything a restart needs to bring this window back.
  QJsonObject sessionJson() const;
  QJsonObject geometryJson() const;
  static QJsonArray openSessions();
  void updateTitle();
  void updateColors();
  // Adds the page if it is not one yet, and opens its details.
  void editFavorite();
  void openFavorite(int id, const QString& where);
  // In tabs behind this one ("tab") or in a window ("window", "private"). False
  // when |where| says neither.
  bool openElsewhere(const QStringList& urls, const QString& where);
  // Takes a while, so the answer has the number of the operation.
  QJsonObject importFrom(const ImportSource& source, const QStringList& what);
  void importFile(bool passwords);
  // Asks whether to keep the login just made in that tab.
  void offerToSave(int tab_id);
  // Shows the accounts kept for the login form in that tab.
  void offerToFill(int tab_id, const QJsonObject& field);
  bool takeFillKey(int key);
  void takeFill(int index);
  bool fillLogin(const QString& user);
  void fillLoginShortcut();
  // What has to do with kept passwords; empty when |op| does not.
  QJsonObject vaultAction(const QString& op, const QJsonObject& params);
  QJsonObject clearData(const QJsonObject& params);
  // Shows what the address bar offers for the text in it.
  QJsonObject suggest(const QJsonObject& params);
  // Shows where the link under the pointer leads.
  void showLink(int tab_id, const QString& url);
  void copyImage(int tab_id, const QString& url);
  void openFile();
  // Where the user keeps downloads, or where they say.
  void savePage(PageFile kind);
  // All tabs of the window into a new folder.
  void favoriteAll();
  // A link, text or files dropped on the chrome: {text, title, files, onto}.
  QJsonObject drop(const QJsonObject& params);
  QStringList droppedUrls(const QJsonObject& params) const;
  // A tab let go of at |at| on the screen. False when no window takes it.
  bool dropTabElsewhere(int tab_id, const CefPoint& at);
  // Asks for a file or a folder; |done| is not called when cancelled.
  void chooseFile(cef_file_dialog_mode_t mode, const QString& title,
                  const QString& start, const QString& filter,
                  std::function<void(const QString& path)> done);

  // Keyboard shortcuts are window accelerators, so they work wherever focus is.
  void registerAccelerators();
  void runShortcut(const QString& name);
  void openNewTab();
  // Another window comes to the front. Asking for the focus of a page here
  // would bring this one back.
  void yieldFocus();
  void focusContent();
  void focusAddress();
  // The page the user is looking at: the active tab, or an agent's while their
  // panel is open.
  BrowserTab* frontTab() const;

  // The panel with the agents' tabs. Their pages are always as large as they
  // are shown there: opening it must not change what an agent works with.
  void ensureAsideUi();
  void openAside();
  void closeAside(bool keep_focus = false);
  void toggleAside();
  void showSelectedAside();
  void placeAside();
  bool runAsideShortcut(const QString& name);
  QJsonObject asideJson() const;
  QJsonObject asideAction(const QString& op, const QJsonObject& params);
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
  void foldOverlay();
  void setOverlayKeys(bool navigation, bool escape);
  void syncPrompt();

  void setFullscreen(bool fullscreen);
  void updateFullscreenChrome();
  void updateFrame();
  void updateDragRegions();
  void setChromeRowHeight();
  void notifyUi();
  // A |secret| is taken off the clipboard again after a while.
  void copyText(const QString& text, bool secret = false);
  void scheduleApplyLayout();
  void applyLayout();
  void closeChromeView(CefRefPtr<ChromeUiView>& ui,
                       CefRefPtr<CefBrowserView>& view);
  void scheduleUpdateContent();
  void updateContent();
  void hideInactiveTabs();
  // |full| adds the lists only panels need (history, workspaces).
  QJsonObject stateJson(bool full) const;
  // What only the chrome itself gets to know: logins, and translating.
  QJsonObject pageToolsJson() const;
  bool ownsBrowser(int browser_id) const;
  BrowserTab* tabOfBrowser(int browser_id) const;
  // |asking| is the tab the page runs in, or null for the chrome.
  QJsonObject handleChromeApi(const QString& path, const QJsonObject& params,
                              const BrowserTab* asking);
  QJsonObject handleChromeAction(const QJsonObject& params);

  const WindowOptions options_;
  BrowserTabs* const tabs_;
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

  // |aside_layer_| lies in |content_|, under the active page or on top of it. It
  // holds the frame drawn by agents.html, and on that the pages themselves.
  CefRefPtr<CefPanel> aside_layer_;
  CefRefPtr<CefPanel> aside_slot_;   // keeps the pages inside the frame
  CefRefPtr<CefPanel> aside_pages_;
  CefRefPtr<ChromeUiView> aside_ui_;
  CefRefPtr<CefBrowserView> aside_ui_view_;
  CefRect aside_frame_;              // in |content_|
  bool aside_ready_ = false;         // its page can be shown
  bool aside_open_ = false;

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
  QTimer overlay_fade_;  // until the closed one is out of sight
  QElapsedTimer chrome_asked_;  // when focus was last sent to the chrome UI
  int overlay_x_ = 0;
  int overlay_y_ = 0;
  int overlay_w_ = 0;

  LinkAddress link_address_;
  SearchSuggestions searches_;
  QStringList found_searches_;  // the last answer
  int chosen_offer_ = 0;        // the line of such a list

  bool focus_content_ = true;    // where focus belongs once a tab is ready
  bool yielding_ = false;
  int fill_above_ = 0;          // where the field of a login begins
  bool find_open_ = false;
  bool fullscreen_ = false;       // F11
  bool page_fullscreen_ = false;  // Element.requestFullscreen()
  bool peek_chrome_ = false;      // chrome shown on demand in fullscreen
  bool notify_queued_ = false;
  bool shutting_down_ = false;
  bool destroyed_ = false;
  QString title_;
  int frame_ = -1;
  int window_width_ = 1200;
  int window_height_ = 800;
  bool window_maximized_ = false;

  CefRefPtr<CefView> shown_view_;
  QList<CefRefPtr<CefView>> content_views_;
  bool update_content_queued_ = false;
  bool apply_layout_queued_ = false;
  bool tabs_on_left_ = false;

  // QObject owns lifetime; CEF only holds a non-owning reference.
  void AddRef() const override { ref_count_.fetch_add(1); }
  bool Release() const override;
  bool HasOneRef() const override { return ref_count_.load() == 1; }
  bool HasAtLeastOneRef() const override { return ref_count_.load() >= 1; }
  mutable std::atomic<int> ref_count_{0};
};
