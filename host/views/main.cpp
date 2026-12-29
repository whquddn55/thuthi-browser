// thuthi-browser (CEF Views edition): native Views UI + CEF browser views.
// No Qt GUI dependency: Qt Core/Network only for local sockets and timers.

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QTimer>

#include "app.h"
#include "all_tabs.h"
#include "chrome_ui.h"
#include "cdp_server.h"
#include "control_server.h"
#include "include/base/cef_compiler_specific.h"
#include "include/cef_app.h"
#include "include/cef_command_line.h"
#include "pb_bridge.h"
#include "phone_link.h"
#include "tailnet.h"
#include "updater.h"
#include "vault.h"
#include "views_window.h"

#if defined(Q_OS_UNIX)
#include <QSocketNotifier>
#include <csignal>
#include <fcntl.h>
#include <unistd.h>
#endif
#if defined(OS_LINUX)
#include "linux_codecs.h"
#endif
#if defined(OS_WIN)
#include <windows.h>
#include <shellapi.h>
#include "include/cef_sandbox_win.h"
#include <string>
#include <vector>
#endif
#if defined(OS_MAC)
#include "include/wrapper/cef_library_loader.h"
#include "mac/application_mac.h"
#include "mac/cookie_key.h"
#include <cstring>
#endif

#if defined(Q_OS_UNIX)
// CEF would end the process on the spot, and with it what was not saved yet.
// Logging out and `kill` close the windows instead, like the user would.
static int g_signal_pipe[2];

static void QuitOnSignals() {
  if (pipe(g_signal_pipe) != 0) return;
  for (int end : g_signal_pipe) {
    fcntl(end, F_SETFD, FD_CLOEXEC);  // macOS has no pipe2()
    fcntl(end, F_SETFL, O_NONBLOCK);
  }
  auto* notifier = new QSocketNotifier(g_signal_pipe[0], QSocketNotifier::Read,
                                       QCoreApplication::instance());
  QObject::connect(notifier, &QSocketNotifier::activated, notifier,
                   [notifier]() {
                     notifier->setEnabled(false);
                     ViewsWindow::quit();
                   });
  struct sigaction action = {};
  action.sa_handler = [](int) {
    const char byte = 0;
    [[maybe_unused]] const ssize_t n = write(g_signal_pipe[1], &byte, 1);
  };
  // A second one ends it for good.
  action.sa_flags = SA_RESETHAND;
  for (int signal : {SIGTERM, SIGINT, SIGHUP}) {
    sigaction(signal, &action, nullptr);
  }
}
#endif

static int RunApp(const CefMainArgs& main_args, int argc, char* argv[],
                  void* sandbox_info = nullptr) {
#if defined(OS_MAC)
  CefScopedLibraryLoader library_loader;
  if (!library_loader.LoadInMain()) {
    return 1;
  }
  StartMacApplication();
  // One loop for Cocoa, CEF and Qt: this makes Qt join the main CFRunLoop.
  qputenv("QT_EVENT_DISPATCHER_CORE_FOUNDATION", "1");
#endif
  QCoreApplication qt_app(argc, argv);
  qt_app.setApplicationName("thuthi-browser");
#if defined(OS_LINUX)
  GetCodecs(argv);
#endif

  const QStringList args = QCoreApplication::arguments().mid(1);
  const QStringList initialUrls = UrlsFromArguments(args, QDir::currentPath());
  for (const QString& arg : args) {
    if (arg.startsWith("--tabs=")) {
      AllTabs::instance()->forceTabsPosition(arg.mid(7));
    }
  }

  CefSettings settings;
  settings.no_sandbox = !SandboxActive();
  if (settings.no_sandbox) qWarning("pages run without a sandbox");
  settings.windowless_rendering_enabled = false;
  const bool cef_loop = CanUseCefMessageLoop();
  settings.external_message_pump = !cef_loop;
  settings.remote_debugging_port = 0;
  settings.persist_session_cookies = true;
  settings.log_severity = LOGSEVERITY_WARNING;
#if defined(Q_OS_UNIX)
  settings.disable_signal_handlers = true;
#endif

  CefString(&settings.root_cache_path)
      .FromString(QDir::toNativeSeparators(ProfileDir()).toStdString());

#if defined(OS_MAC)
  // By itself CEF looks for "<CFBundleName> Helper.app".
  const QString helper = QStringLiteral("thuthi_browser_views Helper");
  CefString(&settings.browser_subprocess_path)
      .FromString(QDir::cleanPath(QCoreApplication::applicationDirPath() +
                                  "/../Frameworks/" + helper +
                                  ".app/Contents/MacOS/" + helper)
                      .toStdString());
  CefString(&settings.keychain_service_name) = kCookieKeyService;
  CefString(&settings.keychain_account_name) = kCookieKeyAccount;
#endif

  CefRefPtr<BrowserApp> cef_app(new BrowserApp());
  if (!CefInitialize(main_args, settings, cef_app.get(), sandbox_info)) {
    // The running browser took over the request: that is a success.
    const int code = CefGetExitCode();
    return code == CEF_RESULT_CODE_NORMAL_EXIT_PROCESS_NOTIFIED ? 0 : code;
  }
#if defined(Q_OS_UNIX)
  QuitOnSignals();
#endif
  RegisterChromeSchemeHandler(CefRequestContext::GetGlobalContext());
  SetChromeApiHandler(&ViewsWindow::answer);
  SetRelaunchHandler(&ViewsWindow::relaunch);
#if defined(OS_MAC)
  ShowMacMenu();
#endif

  ControlServer control_server;
  QString controlName = qEnvironmentVariable("CB_CONTROL_SOCKET");
  if (controlName.isEmpty()) {
#ifdef Q_OS_UNIX
    controlName = QStringLiteral("/tmp/thuthi-browser-control-%1").arg(getuid());
#else
    controlName = QStringLiteral("thuthi-browser-control");
#endif
  }
  if (!control_server.start(controlName)) {
    qWarning("control server failed to listen on %s", qPrintable(controlName));
  } else {
    qInfo("control socket: %s", qPrintable(control_server.serverName()));
  }

  CdpServer cdp_server;
  QString cdpName = qEnvironmentVariable("CB_CDP_SOCKET");
  if (cdpName.isEmpty()) {
#ifdef Q_OS_UNIX
    cdpName = QStringLiteral("/tmp/thuthi-browser-cdp-%1").arg(getuid());
#else
    cdpName = QStringLiteral("thuthi-browser-cdp");
#endif
  }
  if (!cdp_server.start(cdpName)) {
    qWarning("cdp server failed to listen on %s", qPrintable(cdpName));
  } else {
    qInfo("cdp socket: %s", qPrintable(cdp_server.serverName()));
  }

  PbBridge::instance()->setSockets(cdp_server.serverName(),
                                   control_server.serverName());

  QTimer pump_timer;
  if (!cef_loop) {
    QObject::connect(&pump_timer, &QTimer::timeout,
                     []() { CefDoMessageLoopWork(); });
    pump_timer.start(16);
  }

  ViewsWindow::start(initialUrls, args.contains("--private-window"),
                     args.contains("--restore-tabs"));
  const int result = cef_loop ? RunCefMessageLoop() : qt_app.exec();

  Vault::instance()->shutdown();
  PbBridge::instance()->shutdown();
  Tailnet::instance()->shutdown();
  PhoneLink::instance()->shutdown();
  Updater::instance()->shutdown();
  cdp_server.shutdown();
  if (!cef_loop) {
    pump_timer.stop();
    CefDoMessageLoopWork();
  }
  CefShutdown();
  Updater::instance()->finish();
  return result;
}

#if defined(OS_WIN)
#if defined(CEF_USE_BOOTSTRAP)
CEF_BOOTSTRAP_EXPORT int RunWinMain(HINSTANCE hInstance,
                                    LPWSTR lpCmdLine,
                                    int nCmdShow,
                                    void* sandbox_info,
                                    cef_version_info_t* version_info) {
#else
NO_STACK_PROTECTOR int APIENTRY wWinMain(HINSTANCE hInstance,
                                         HINSTANCE hPrevInstance,
                                         PWSTR lpCmdLine,
                                         int nCmdShow) {
  void* sandbox_info = nullptr;
#endif
  int argc = 0;
  LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
  std::vector<std::string> args;
  std::vector<char*> argv;
  if (wargv) {
    for (int i = 0; i < argc; ++i) {
      int len = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr, 0,
                                    nullptr, nullptr);
      std::string s(len > 0 ? len - 1 : 0, '\0');
      if (len > 1) {
        WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, s.data(), len, nullptr,
                            nullptr);
      }
      args.push_back(s);
    }
    LocalFree(wargv);
  }
  for (std::string& a : args) argv.push_back(a.data());
  argv.push_back(nullptr);
  CefMainArgs main_args(hInstance);
  int exit_code = 0;
  {
    CefRefPtr<BrowserApp> subprocess_app(new BrowserApp());
    exit_code = CefExecuteProcess(main_args, subprocess_app, sandbox_info);
  }
  if (exit_code >= 0) {
    return exit_code;
  }
  return RunApp(main_args, static_cast<int>(args.size()), argv.data(),
                sandbox_info);
}
#else
NO_STACK_PROTECTOR int main(int argc, char* argv[]) {
  CefMainArgs main_args(argc, argv);
#if defined(OS_MAC)
  if (argc > 1 && strcmp(argv[1], kTakeCookieKeySwitch) == 0) {
    return TakeCookieKey();
  }
  // The other processes are the Helper apps, and CEF is not loaded yet.
  return RunApp(main_args, argc, argv);
#else
  int exit_code = 0;
  {
    CefRefPtr<BrowserApp> subprocess_app(new BrowserApp());
    exit_code = CefExecuteProcess(main_args, subprocess_app, nullptr);
  }
  if (exit_code >= 0) {
    return exit_code;
  }
  return RunApp(main_args, argc, argv);
#endif
}
#endif
