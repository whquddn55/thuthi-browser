#pragma once

#include <QJsonObject>
#include <QString>
#include <functional>
#include <vector>

#include "include/cef_browser.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_browser_view_delegate.h"
#include "include/cef_client.h"
#include "include/cef_drag_handler.h"
#include "include/cef_request_handler.h"
#include "include/cef_life_span_handler.h"
#include "include/cef_load_handler.h"
#include "include/cef_display_handler.h"

// The chrome UI is real HTML/CSS rendered in CEF browser views and served from
// the internal thb:// custom scheme (no TCP port). Pages fetch
// thb://chrome/api/state and thb://chrome/api/action; those requests are
// dispatched on the CEF UI thread through this handler.
using ChromeApiHandler =
    std::function<QJsonObject(const QString& path, const QJsonObject& params)>;

void SetChromeApiHandler(ChromeApiHandler handler);
void ClearChromeApiHandler();

// Registers the thb:// scheme handler factory. Call once after CefInitialize.
void RegisterChromeSchemeHandler();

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
                     public CefKeyboardHandler,
                     public CefFocusHandler,
                     public CefRequestHandler,
                     public CefBrowserViewDelegate {
 public:
  explicit ChromeUiView(ChromePart part, const QString& custom_url = QString());

  CefRefPtr<CefBrowserView> Create();
  void Close();
  void ExecuteJavaScript(const QString& code);
  // Clears the page background so a rounded panel shows what is behind it.
  void MakeTransparent();
  void CopyText(const QString& text);
  // Lets the page take keys before it hears that it has focus. Opening a tab
  // moves focus to the new page and back, and what the user types meanwhile
  // would otherwise be dropped.
  void KeepKeyboardReady();
  void setFindBarVisible(bool visible) { find_bar_ = visible; }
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
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  CefRefPtr<CefFocusHandler> GetFocusHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }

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

  // CefRequestHandler
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                 TerminationStatus status,
                                 int error_code,
                                 const CefString& error_string) override;

  // CefDragHandler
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
  ChromePart part_;
  QString custom_url_;
  bool find_bar_ = false;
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
