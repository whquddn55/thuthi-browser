#include "app.h"

#include <QStandardPaths>
#include <QAbstractEventDispatcher>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QTimer>
#include <QUrl>
#include <algorithm>
#include <utility>
#include <vector>

#include "include/cef_app.h"
#include "include/cef_command_line.h"
#include "thb_scheme.h"

namespace {
bool g_cef_loop_running = false;
}  // namespace

bool CanUseCefMessageLoop() {
#if defined(Q_OS_LINUX)
  // Qt's glib dispatcher attaches its sources to the default main context,
  // which is the context CefRunMessageLoop() iterates. One loop then serves
  // both. Pumping CEF from Qt timers instead keeps a core busy while idle,
  // because Qt spins on CEF's glib sources.
  const QAbstractEventDispatcher* dispatcher =
      QAbstractEventDispatcher::instance();
  return dispatcher && dispatcher->inherits("QEventDispatcherGlib");
#else
  return false;
#endif
}

int RunCefMessageLoop() {
  // Run inside exec() so deleteLater() and quit() keep their usual semantics.
  QTimer::singleShot(0, QCoreApplication::instance(), []() {
    g_cef_loop_running = true;
    CefRunMessageLoop();
    g_cef_loop_running = false;
    QCoreApplication::quit();
  });
  return QCoreApplication::exec();
}

void QuitApp() {
  if (g_cef_loop_running) {
    CefQuitMessageLoop();
  } else {
    QCoreApplication::quit();
  }
}

BrowserApp::BrowserApp(QObject* parent) : QObject(parent) {}

void BrowserApp::OnScheduleMessagePumpWork(int64_t delay_ms) {
  // Called on the CEF UI thread. Forward to the Qt main thread and kick a
  // zero-delay pump soon when CEF asks for immediate work.
  if (delay_ms > 0) {
    return;  // the periodic pump in main.cpp already runs at 16ms
  }
  QMetaObject::invokeMethod(
      QCoreApplication::instance(),
      []() {
        QTimer::singleShot(0, QCoreApplication::instance(),
                           []() { CefDoMessageLoopWork(); });
      },
      Qt::QueuedConnection);
}

namespace {
std::function<void(const QStringList&)> g_relaunch_handler;
}  // namespace

QString ProfileDir() {
  static const QString dir = []() {
    const QString chosen = qEnvironmentVariable("CB_PROFILE_DIR");
    if (!chosen.isEmpty()) return QDir::current().absoluteFilePath(chosen);
    const QString here = QDir::current().absoluteFilePath("profile-app");
    if (QFileInfo(here).isDir()) return here;
    return QStandardPaths::writableLocation(
               QStandardPaths::GenericDataLocation) +
           "/thuthi-browser";
  }();
  return dir;
}

QStringList UrlsFromArguments(const QStringList& arguments,
                              const QString& directory) {
  QStringList urls;
  for (const QString& argument : arguments) {
    if (argument.startsWith("--open=")) {
      urls += argument.mid(7).split(',', Qt::SkipEmptyParts);
    } else if (!argument.startsWith('-') && !argument.isEmpty()) {
      const QFileInfo file(QDir(directory), argument);
      urls += file.exists()
                  ? QUrl::fromLocalFile(file.absoluteFilePath()).toString()
                  : argument;
    }
  }
  return urls;
}

void SetRelaunchHandler(std::function<void(const QStringList&)> handler) {
  g_relaunch_handler = std::move(handler);
}

bool BrowserApp::OnAlreadyRunningAppRelaunch(
    CefRefPtr<CefCommandLine> command_line,
    const CefString& current_directory) {
  QStringList arguments;
  if (command_line->HasSwitch("open")) {
    arguments += "--open=" + QString::fromStdString(
                                 command_line->GetSwitchValue("open").ToString());
  }
  std::vector<CefString> plain;
  command_line->GetArguments(plain);
  for (const CefString& argument : plain) {
    arguments += QString::fromStdString(argument.ToString());
  }
  if (g_relaunch_handler) {
    g_relaunch_handler(UrlsFromArguments(
        arguments, QString::fromStdString(current_directory.ToString())));
  }
  // Always handled: the default would open a stock Chrome window.
  return true;
}

void BrowserApp::OnContextInitialized() {
  // Browser creation is driven by the Views window.
}

void BrowserApp::OnRegisterCustomSchemes(
    CefRawPtr<CefSchemeRegistrar> registrar) {
  RegisterThbScheme(registrar);
}

void BrowserApp::OnBeforeCommandLineProcessing(
    const CefString& process_type,
    CefRefPtr<CefCommandLine> command_line) {
  if (!process_type.empty()) {
    return;
  }
  // Default keeps the regular Chromium multi-process model (renderer crash
  // isolation, GPU acceleration). Extra-light opt-ins:
  //   CB_DISABLE_GPU=1    skip the GPU process (~20MB PSS)
  //   CB_SINGLE_PROCESS=1 CEF single-process + no-zygote (~65MB PSS, no
  //                       renderer crash isolation; for experiments only)
  if (qEnvironmentVariableIsSet("CB_DISABLE_GPU")) {
    command_line->AppendSwitch("disable-gpu");
  }
  if (qEnvironmentVariableIsSet("CB_SINGLE_PROCESS")) {
    command_line->AppendSwitch("single-process");
    command_line->AppendSwitch("no-zygote");
  }
  // Loading the cookie store waits for the desktop keyring, and a keyring that
  // does not answer delays the first page by a 25s D-Bus timeout. Pass
  // --password-store=gnome-libsecret (or kwallet6) to opt back in.
  if (!command_line->HasSwitch("password-store")) {
    command_line->AppendSwitchWithValue("password-store", "basic");
  }
  // Slightly lighter without affecting browsing behaviour: no spare renderer
  // and no background networking/components.
  command_line->AppendSwitch("disable-features=SpareRendererForSitePerProcess");
  command_line->AppendSwitch("disable-background-networking");
  command_line->AppendSwitch("disable-component-update");
  command_line->AppendSwitch("disable-sync");
  command_line->AppendSwitch("disable-default-apps");
  command_line->AppendSwitch("disable-domain-reliability");
  command_line->AppendSwitch("disable-client-side-phishing-detection");
  command_line->AppendSwitch("no-pings");
}
