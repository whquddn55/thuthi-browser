#pragma once

#include <QJsonObject>
#include <QByteArray>
#include <QString>
#include <QStringList>
#include <functional>
#include <vector>

#include "include/cef_browser.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_browser_view_delegate.h"
#include "include/views/cef_window.h"
#include "include/cef_client.h"
#include "include/cef_context_menu_handler.h"
#include "include/cef_drag_handler.h"
#include "include/cef_permission_handler.h"
#include "include/cef_request_handler.h"
#include "include/cef_life_span_handler.h"
#include "include/cef_load_handler.h"
#include "include/cef_display_handler.h"

// The chrome UI is real HTML/CSS rendered in CEF browser views and served from
// the internal thb:// custom scheme (no TCP port). Pages fetch
// thb://chrome/api/state and thb://chrome/api/action; those requests are
// dispatched on the CEF UI thread through this handler. |browser_id| is the
// browser the asking page runs in, which tells the window.
using ChromeApiHandler = std::function<QJsonObject(
    int browser_id, const QString& path, const QJsonObject& params)>;

// Call once, before the first page of ours is loaded.
void SetChromeApiHandler(ChromeApiHandler handler);

// Lets pages in |context| load thb:// addresses.
void RegisterChromeSchemeHandler(CefRefPtr<CefRequestContext> context);

// What the pages of ours look like, for the native surfaces around them. The
// chrome pages report it, as only they know what "like the system" comes to.
bool ChromeIsDark();
void SetChromeIsDark(bool dark);
cef_color_t ChromeStripColor(bool dark);
cef_color_t ChromeSurfaceColor(bool dark);
cef_color_t ChromeLineColor(bool dark);
cef_color_t ChromeTextColor(bool dark);  // muted

// What the taskbar shows. On macOS it comes from the bundle.
void SetAppIcon(CefRefPtr<CefWindow> window);

// The page with the user's settings and passwords. No other program gets to see
// it, see BrowserTab::ofTheUser().
inline constexpr char kSettingsUrl[] = "thb://chrome/settings.html";

enum class ChromePart {
  kTop,      // tab strip + toolbar (horizontal tab mode)
  kToolbar,  // toolbar only (vertical tab mode)
  kSidebar,  // vertical tab list (vertical tab mode)
};

// Owns one CEF browser view that renders a piece of the Edge-like chrome UI.
class ChromeUiView : public CefClient,
                     public CefLifeSpanHandler,
                     public CefLoadHandler,
                     public CefDisplayHandler,
                     public CefDragHandler,
                     public CefContextMenuHandler,
                     public CefKeyboardHandler,
                     public CefFocusHandler,
                     public CefPermissionHandler,
                     public CefRequestHandler,
                     public CefBrowserViewDelegate {
 public:
  // Private windows look different.
  ChromeUiView(ChromePart part, bool is_private,
               const QString& custom_url = QString());

  CefRefPtr<CefBrowserView> Create();
  void Close();
  void ExecuteJavaScript(const QString& code);
  CefRefPtr<CefBrowser> browser() const { return browser_; }
  int browserId() const { return browser_ ? browser_->GetIdentifier() : 0; }
  // Clears the page background so a rounded panel shows what is behind it.
  void MakeTransparent();
  // Runs |code| as if the user had just clicked, for what pages may not do by
  // themselves.
  void ExecuteAsUser(const QString& code);
  void CopyText(const QString& text);
  void CopyImage(const QByteArray& png);
  // The files the user is dragging over one of these pages, which itself only
  // gets to know that there are some.
  static const QStringList& draggedFiles();
  // Empties the clipboard if |text| is still on it.
  void ForgetCopy(const QString& text);
  // Lets the page take keys before it hears that it has focus. Opening a tab
  // moves focus to the new page and back, and what the user types meanwhile
  // would otherwise be dropped.
  void KeepKeyboardReady();
  void setFindBarVisible(bool visible) { find_bar_ = visible; }
  void setFavoritesBarVisible(bool visible) { favorites_bar_ = visible; }
  void setDragRegionsChanged(std::function<void()> callback) {
    drag_changed_ = std::move(callback);
  }
  void setGotFocus(std::function<void()> callback) {
    got_focus_ = std::move(callback);
  }
  // Asked before the page sees the Escape key; true keeps it from the page.
  void setEscape(std::function<bool()> callback) {
    escape_ = std::move(callback);
  }
  // Called once the page is back after its process ended.
  void setRecovered(std::function<void()> callback) {
    recovered_ = std::move(callback);
  }
  const std::vector<CefDraggableRegion>& draggableRegions() const {
    return drag_regions_;
  }

  // CefClient
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefDragHandler> GetDragHandler() override { return this; }
  CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override {
    return this;
  }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  CefRefPtr<CefFocusHandler> GetFocusHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefPermissionHandler> GetPermissionHandler() override {
    return this;
  }

  // CefLifeSpanHandler
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;
  bool OnBeforePopup(CefRefPtr<CefBrowser> browser,
                     CefRefPtr<CefFrame> frame,
                     int popup_id,
                     const CefString& target_url,
                     const CefString& target_frame_name,
                     cef_window_open_disposition_t target_disposition,
                     bool user_gesture,
                     const CefPopupFeatures& popupFeatures,
                     CefWindowInfo& windowInfo,
                     CefRefPtr<CefClient>& client,
                     CefBrowserSettings& settings,
                     CefRefPtr<CefDictionaryValue>& extra_info,
                     bool* no_javascript_access) override;

  // CefKeyboardHandler
  bool OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                     const CefKeyEvent& event,
                     CefEventHandle os_event,
                     bool* is_keyboard_shortcut) override;

  // CefFocusHandler
  void OnGotFocus(CefRefPtr<CefBrowser> browser) override {
    if (got_focus_) got_focus_();
  }

  // CefLoadHandler
  void OnLoadEnd(CefRefPtr<CefBrowser> browser,
                 CefRefPtr<CefFrame> frame,
                 int httpStatusCode) override;
  void OnLoadError(CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefFrame> frame,
                   ErrorCode errorCode,
                   const CefString& errorText,
                   const CefString& failedUrl) override;

  // CefPermissionHandler
  bool OnShowPermissionPrompt(
      CefRefPtr<CefBrowser> browser,
      uint64_t prompt_id,
      const CefString& requesting_origin,
      uint32_t requested_permissions,
      CefRefPtr<CefPermissionPromptCallback> callback) override;

  // CefRequestHandler
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                 TerminationStatus status,
                                 int error_code,
                                 const CefString& error_string) override;

  // CefContextMenuHandler
  void OnBeforeContextMenu(CefRefPtr<CefBrowser> browser,
                           CefRefPtr<CefFrame> frame,
                           CefRefPtr<CefContextMenuParams> params,
                           CefRefPtr<CefMenuModel> model) override;
  bool OnContextMenuCommand(CefRefPtr<CefBrowser> browser,
                            CefRefPtr<CefFrame> frame,
                            CefRefPtr<CefContextMenuParams> params,
                            int command_id,
                            EventFlags event_flags) override;

  // CefDragHandler
  bool OnDragEnter(CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefDragData> data,
                   DragOperationsMask mask) override;
  void OnDraggableRegionsChanged(
      CefRefPtr<CefBrowser> browser,
      CefRefPtr<CefFrame> frame,
      const std::vector<CefDraggableRegion>& regions) override;

  // CefDisplayHandler
  bool OnConsoleMessage(CefRefPtr<CefBrowser> browser,
                        cef_log_severity_t level,
                        const CefString& message,
                        const CefString& source,
                        int line) override;

  // CefBrowserViewDelegate
  cef_runtime_style_t GetBrowserRuntimeStyle() override {
    return CEF_RUNTIME_STYLE_ALLOY;
  }
  CefSize GetPreferredSize(CefRefPtr<CefView> view) override;

 private:
  const ChromePart part_;
  const bool is_private_;
  const QString custom_url_;
  bool find_bar_ = false;
  bool favorites_bar_ = false;
  std::vector<CefDraggableRegion> drag_regions_;
  std::function<void()> drag_changed_;
  CefRefPtr<CefBrowser> browser_;
  std::function<void()> recovered_;
  std::function<bool()> escape_;
  std::function<void()> got_focus_;
  bool recovering_ = false;
  int crashes_ = 0;
  IMPLEMENT_REFCOUNTING(ChromeUiView);
};
