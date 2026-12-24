#pragma once

#include <QJsonObject>
#include <QString>
#include <functional>

#include "include/cef_browser.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_browser_view_delegate.h"
#include "include/cef_client.h"
#include "include/cef_life_span_handler.h"
#include "include/cef_keyboard_handler.h"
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
                     public CefKeyboardHandler,
                     public CefBrowserViewDelegate {
 public:
  explicit ChromeUiView(ChromePart part, const QString& custom_url = QString());

  CefRefPtr<CefBrowserView> Create();
  void Close();
  void ExecuteJavaScript(const QString& code);
  void FocusBrowser();
  void ClickAt(int x, int y);
  bool hasBrowser() const { return browser_ != nullptr; }

  // CefClient
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }

  // CefLifeSpanHandler
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;
  bool OnBeforePopup(CefRefPtr<CefBrowser> browser,
                     CefRefPtr<CefFrame> frame,
                     int popup_id,
                     const CefString& target_url,
                     const CefString& target_frame_name,
                     WindowOpenDisposition target_disposition,
                     bool user_gesture,
                     const CefPopupFeatures& popupFeatures,
                     CefWindowInfo& windowInfo,
                     CefRefPtr<CefClient>& client,
                     CefBrowserSettings& settings,
                     CefRefPtr<CefDictionaryValue>& extra_info,
                     bool* no_javascript_access) override;

  // CefLoadHandler
  void OnLoadError(CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefFrame> frame,
                   ErrorCode errorCode,
                   const CefString& errorText,
                   const CefString& failedUrl) override;

  // CefKeyboardHandler
  bool OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                     const CefKeyEvent& event,
                     CefEventHandle os_event,
                     bool* is_keyboard_shortcut) override;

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
  bool focus_on_create_ = false;
  CefRefPtr<CefBrowser> browser_;
  IMPLEMENT_REFCOUNTING(ChromeUiView);
};
