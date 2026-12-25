#pragma once

#include <QObject>
#include <QStringList>
#include <functional>

#include "include/cef_app.h"
#include "include/cef_scheme.h"
#include "page_script.h"

// CEF application object. With external_message_pump=true, the Qt event
// loop pumps CEF through CefDoMessageLoopWork().
// True when one CefRunMessageLoop() can also drive Qt's events.
bool CanUseCefMessageLoop();
// Runs that shared loop until QuitApp(). Requires CanUseCefMessageLoop().
int RunCefMessageLoop();
// Leaves the main loop, whichever kind is running.
void QuitApp();

// Whether pages run in the sandbox of the engine, so that one that takes over
// its process still cannot reach files or other programs. On where the system
// allows it: Linux needs user namespaces, or chrome-sandbox next to the browser
// owned by root with mode 4755. CB_NO_SANDBOX=1 turns it off.
bool SandboxActive();

// Where this browser keeps everything, as an absolute path: CB_PROFILE_DIR, or
// profile-app in the current folder where there is one already (it used to be
// made wherever the browser was started), or the user's data folder.
QString ProfileDir();

// The pages named on a command line: --open=a,b and plain arguments.
QStringList UrlsFromArguments(const QStringList& arguments,
                              const QString& directory);
// Called when the browser is started again while it is already running.
void SetRelaunchHandler(
    std::function<void(const QStringList& urls, bool new_window,
                       bool is_private)> handler);

class BrowserApp : public QObject, public CefApp, public CefBrowserProcessHandler {
  Q_OBJECT

 public:
  explicit BrowserApp(QObject* parent = nullptr);

  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override {
    return this;
  }
  CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override {
    return page_script_;
  }

  void OnScheduleMessagePumpWork(int64_t delay_ms) override;
  void OnContextInitialized() override;
  bool OnAlreadyRunningAppRelaunch(
      CefRefPtr<CefCommandLine> command_line,
      const CefString& current_directory) override;
  void OnBeforeChildProcessLaunch(
      CefRefPtr<CefCommandLine> command_line) override;
  void OnBeforeCommandLineProcessing(
      const CefString& process_type,
      CefRefPtr<CefCommandLine> command_line) override;
  void OnRegisterCustomSchemes(
      CefRawPtr<CefSchemeRegistrar> registrar) override;

 private:
  const CefRefPtr<CefRenderProcessHandler> page_script_ =
      new PageScriptHandler();
  IMPLEMENT_REFCOUNTING(BrowserApp);
};
