// thuthi-browser app entry point.
// Qt Quick (QML) native shell + CEF off-screen rendered web content.

#include <QDebug>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QTimer>
#include <QUrl>
#include <filesystem>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

#include "app.h"
#include "browser_tabs.h"
#include "cdp_server.h"
#include "control_server.h"
#include "cef_view.h"
#include "include/base/cef_compiler_specific.h"
#include "include/cef_app.h"
#include "include/cef_command_line.h"

NO_STACK_PROTECTOR int main(int argc, char* argv[]) {
  // Lightweight default: render the QML shell with Qt Quick's software scene
  // graph instead of pulling Mesa/llvmpipe GL into the browser process.
  // Override with QT_QUICK_BACKEND=rhi if a GPU-backed UI is wanted.
  if (!qEnvironmentVariableIsSet("QT_QUICK_BACKEND")) {
    qputenv("QT_QUICK_BACKEND", "software");
  }
  CefMainArgs main_args(argc, argv);
  int exit_code = CefExecuteProcess(main_args, nullptr, nullptr);
  if (exit_code >= 0) {
    return exit_code;
  }

  QGuiApplication qt_app(argc, argv);
  qt_app.setApplicationName("thuthi-browser");

  qmlRegisterType<CefView>("ThuthiBrowser", 1, 0, "CefView");

  // --open=URL[,URL...] opens the given URLs as tabs at startup.
  QStringList initialUrls;
  const QStringList args = QCoreApplication::arguments();
  for (int i = 1; i < args.size(); ++i) {
    if (args.at(i).startsWith("--open=")) {
      const QStringList parts =
          args.at(i).mid(7).split(',', Qt::SkipEmptyParts);
      for (const QString& u : parts) {
        initialUrls.append(u);
      }
    }
  }

  CefSettings settings;
  settings.no_sandbox = true;
  settings.windowless_rendering_enabled = true;
  settings.external_message_pump = true;
  // No TCP listeners. CDP is served in-process over a Unix domain socket
  // (CdpServer below). CEF's own remote debugging port stays disabled.
  settings.remote_debugging_port = 0;
  settings.persist_session_cookies = true;
  settings.log_severity = LOGSEVERITY_WARNING;

  std::filesystem::path profile =
      std::filesystem::current_path() / "profile-app";
  CefString(&settings.root_cache_path).FromString(profile.string());

  CefRefPtr<BrowserApp> cef_app(new BrowserApp);

  if (!CefInitialize(main_args, settings, cef_app.get(), nullptr)) {
    return CefGetExitCode();
  }

  // Periodic pump. CEF recommends at most ~33ms between calls when no
  // explicit schedule request arrives.
  QTimer pump_timer;
  QObject::connect(&pump_timer, &QTimer::timeout,
                   []() { CefDoMessageLoopWork(); });
  pump_timer.start(16);

  ControlServer control_server;
  QString controlName = qEnvironmentVariable("CB_CONTROL_SOCKET");
  if (controlName.isEmpty()) {
#ifdef Q_OS_UNIX
    controlName = QStringLiteral("thuthi-browser-control-%1").arg(getuid());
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
    cdpName = QStringLiteral("thuthi-browser-cdp-%1").arg(getuid());
#else
    cdpName = QStringLiteral("thuthi-browser-cdp");
#endif
  }
  if (!cdp_server.start(cdpName)) {
    qWarning("cdp server failed to listen on %s", qPrintable(cdpName));
  } else {
    qInfo("cdp socket: %s", qPrintable(cdp_server.serverName()));
  }

  int result = 0;
  {
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("BrowserTabs",
                                             BrowserTabs::instance());
    engine.rootContext()->setContextProperty("initialTabs", initialUrls);
    engine.load(QUrl::fromLocalFile(QStringLiteral(APP_QML_MAIN)));
    if (engine.rootObjects().isEmpty()) {
      result = 1;
    } else {
      result = qt_app.exec();
    }
  }

  pump_timer.stop();
  CefDoMessageLoopWork();
  CefShutdown();
  return result;
}
