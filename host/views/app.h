#pragma once

#include <QObject>

#include "include/cef_app.h"
#include "include/cef_scheme.h"

// CEF application object. With external_message_pump=true, the Qt event
// loop pumps CEF through CefDoMessageLoopWork().
class BrowserApp : public QObject, public CefApp, public CefBrowserProcessHandler {
  Q_OBJECT

 public:
  explicit BrowserApp(QObject* parent = nullptr);

  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override {
    return this;
  }

  void OnScheduleMessagePumpWork(int64_t delay_ms) override;
  void OnContextInitialized() override;
  void OnBeforeCommandLineProcessing(
      const CefString& process_type,
      CefRefPtr<CefCommandLine> command_line) override;
  void OnRegisterCustomSchemes(
      CefRawPtr<CefSchemeRegistrar> registrar) override;

 private:
  IMPLEMENT_REFCOUNTING(BrowserApp);
};
