#include "simple_handler.h"

#include "include/cef_browser.h"

void SimpleHandler::PlatformTitleChange(CefRefPtr<CefBrowser> browser,
                                        const CefString& title) {
  // Title handling comes later with the QML chrome.
}

