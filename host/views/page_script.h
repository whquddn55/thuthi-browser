#pragma once

#include <map>
#include <string>

#include "include/cef_render_process_handler.h"

// Name of the process messages between ui/page/page.js and the browser. Their
// arguments are a kind and a value, both strings.
inline constexpr char kPageMessage[] = "thb.page";

// Puts ui/page/page.js into every web page. Runs in the renderer processes, so
// it is part of the macOS helper too and must do without Qt.
class PageScriptHandler : public CefRenderProcessHandler {
 public:
  void OnContextCreated(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefFrame> frame,
                        CefRefPtr<CefV8Context> context) override;
  void OnContextReleased(CefRefPtr<CefBrowser> browser,
                         CefRefPtr<CefFrame> frame,
                         CefRefPtr<CefV8Context> context) override;
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefFrame> frame,
                                CefProcessId source_process,
                                CefRefPtr<CefProcessMessage> message) override;

 private:
  struct Page {
    CefRefPtr<CefV8Context> context;
    CefRefPtr<CefV8Value> receive;
    std::string origin;  // "null" for a sandboxed one
  };
  std::map<std::string, Page> pages_;  // by frame

  IMPLEMENT_REFCOUNTING(PageScriptHandler);
};
