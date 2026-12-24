#pragma once

#include <QObject>
#include <QStringList>
#include <functional>

#include "include/cef_app.h"
#include "include/cef_scheme.h"

// CEF application object. With external_message_pump=true, the Qt event
// loop pumps CEF through CefDoMessageLoopWork().
// True when one CefRunMessageLoop() can also drive Qt's events.
bool CanUseCefMessageLoop();
// Runs that shared loop until QuitApp(). Requires CanUseCefMessageLoop().
int RunCefMessageLoop();
// Leaves the main loop, whichever kind is running.
void QuitApp();

// Where this browser keeps everything, as an absolute path: CB_PROFILE_DIR, or
// profile-app in the current folder where there is one already (it used to be
// made wherever the browser was started), or the user's data folder.
QString ProfileDir();

// The pages named on a command line: --open=a,b and plain arguments.
QStringList UrlsFromArguments(const QStringList& arguments,
                              const QString& directory);
// Called when the browser is started again while it is already running.
void SetRelaunchHandler(std::function<void(const QStringList&)> handler);

class BrowserApp : public QObject, public CefApp, public CefBrowserProcessHandler {
  Q_OBJECT

 public:
  explicit BrowserApp(QObject* parent = nullptr);

  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override {
    return this;
  }

  void OnScheduleMessagePumpWork(int64_t delay_ms) override;
  void OnContextInitialized() override;
  bool OnAlreadyRunningAppRelaunch(
      CefRefPtr<CefCommandLine> command_line,
      const CefString& current_directory) override;
  void OnBeforeCommandLineProcessing(
      const CefString& process_type,
      CefRefPtr<CefCommandLine> command_line) override;
  void OnRegisterCustomSchemes(
      CefRawPtr<CefSchemeRegistrar> registrar) override;

 private:
  IMPLEMENT_REFCOUNTING(BrowserApp);
};
