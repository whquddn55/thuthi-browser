// CEF POC entry point for thuthi-browser.
// Verifies: CEF Views window, remote debugging CDP endpoint, Playwright connectOverCDP.

#include <filesystem>
#include <string>

#include "include/base/cef_compiler_specific.h"
#include "include/cef_app.h"
#include "include/cef_command_line.h"
#include "simple_app.h"

NO_STACK_PROTECTOR int main(int argc, char* argv[]) {
  CefMainArgs main_args(argc, argv);

  int exit_code = CefExecuteProcess(main_args, nullptr, nullptr);
  if (exit_code >= 0) {
    return exit_code;
  }

  CefRefPtr<CefCommandLine> command_line =
      CefCommandLine::CreateCommandLine();
  command_line->InitFromArgv(argc, argv);

  CefSettings settings;
  settings.no_sandbox = true;
  settings.log_severity = LOGSEVERITY_WARNING;
  settings.remote_debugging_port = 9222;
  settings.persist_session_cookies = true;

  // Keep the POC profile inside the project so it can be removed cleanly.
  std::filesystem::path profile =
      std::filesystem::current_path() / "profile-poc";
  CefString(&settings.root_cache_path).FromString(profile.string());

  CefRefPtr<SimpleApp> app(new SimpleApp);

  if (!CefInitialize(main_args, settings, app.get(), nullptr)) {
    return CefGetExitCode();
  }

  CefRunMessageLoop();
  CefShutdown();
  return 0;
}
