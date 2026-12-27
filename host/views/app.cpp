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

#if defined(Q_OS_LINUX)
#include <QFile>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sched.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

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
#elif defined(Q_OS_MACOS)
  return true;  // the same with the main CFRunLoop, see main.cpp
#else
  return false;
#endif
}

int RunCefMessageLoop() {
  // Run inside exec() so deleteLater() and quit() keep their usual semantics.
  // Not from a timer: on macOS no other timer would fire inside of it.
  QMetaObject::invokeMethod(
      QCoreApplication::instance(),
      []() {
        g_cef_loop_running = true;
        CefRunMessageLoop();
        g_cef_loop_running = false;
        QCoreApplication::quit();
      },
      Qt::QueuedConnection);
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

#if defined(Q_OS_LINUX)
namespace {

// Tries in a process of its own what the engine is going to do. Some systems
// let anyone make a user namespace but give no rights in it.
bool UserNamespacesWork() {
  const pid_t child = fork();
  if (child < 0) return false;
  if (child == 0) {
    const uid_t uid = getuid();
    char map[64];
    const int size = snprintf(map, sizeof(map), "0 %u 1", uid);
    bool ok = unshare(CLONE_NEWUSER) == 0;
    const int file = ok ? open("/proc/self/uid_map", O_WRONLY) : -1;
    ok = file >= 0 && write(file, map, static_cast<size_t>(size)) == size;
    ok = ok && unshare(CLONE_NEWPID | CLONE_NEWNET) == 0;
    _exit(ok ? 0 : 1);
  }
  int status = 0;
  while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
  }
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool HasSandboxHelper() {
  struct stat info = {};
  const QByteArray path = QFile::encodeName(
      QCoreApplication::applicationDirPath() + "/chrome-sandbox");
  return stat(path.constData(), &info) == 0 && info.st_uid == 0 &&
         (info.st_mode & S_ISUID) && (info.st_mode & S_IXOTH);
}

}  // namespace
#endif

bool SandboxActive() {
#if defined(Q_OS_LINUX)
  static const bool active =
      !qEnvironmentVariableIsSet("CB_NO_SANDBOX") &&
      !qEnvironmentVariableIsSet("CB_SINGLE_PROCESS") &&
      (HasSandboxHelper() || UserNamespacesWork());
  return active;
#elif defined(CEF_USE_SANDBOX) || defined(CEF_USE_BOOTSTRAP)
  return !qEnvironmentVariableIsSet("CB_NO_SANDBOX") &&
         !qEnvironmentVariableIsSet("CB_SINGLE_PROCESS");
#else
  return false;  // built with USE_SANDBOX=OFF
#endif
}

namespace {
std::function<void(const QStringList&, bool, bool)> g_relaunch_handler;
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

void SetRelaunchHandler(
    std::function<void(const QStringList&, bool, bool)> handler) {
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
    g_relaunch_handler(
        UrlsFromArguments(arguments, QString::fromStdString(
                                         current_directory.ToString())),
        command_line->HasSwitch("new-window"),
        command_line->HasSwitch("private-window"));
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

void BrowserApp::OnBeforeChildProcessLaunch(
    CefRefPtr<CefCommandLine> command_line) {
  if (command_line->GetSwitchValue("utility-sub-type").ToString() !=
      "on_device_translation.mojom.OnDeviceTranslationService") {
    return;
  }
  // CEF turns the path of the translation library into lower case on its way
  // to this process, which then finds no such file. The last switch counts.
  QDir versions(ProfileDir() + "/TranslateKit/lib");
  const QStringList names = versions.entryList(
      QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time);
  for (const QString& name : names) {
    const QDir files(versions.filePath(name) + "/TranslateKitFiles");
    const QStringList library =
        files.entryList({"*translatekit*"}, QDir::Files);
    if (library.isEmpty()) continue;
    command_line->AppendSwitchWithValue(
        "translate-kit-binary-path",
        files.filePath(library.first()).toStdString());
    return;
  }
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
  // The key for the cookies is kept where other Chromium browsers keep theirs:
  // in the keyring of the desktop if there is one. Loading the first page waits
  // for it; --password-store=basic does without.
  // Slightly lighter without affecting browsing behaviour: no spare renderer
  // and no background networking/components.
  command_line->AppendSwitchWithValue("disable-features",
                                      "SpareRendererForSitePerProcess");
  command_line->AppendSwitch("disable-background-networking");
  // Components are only fetched when something asks for one, which translating
  // a page does. The regular check would bring some twenty others along, so it
  // is put off by ten years.
  command_line->AppendSwitchWithValue("component-updater",
                                      "initial-delay=315360000");
  command_line->AppendSwitch("disable-sync");
  command_line->AppendSwitch("disable-default-apps");
  command_line->AppendSwitch("disable-domain-reliability");
  command_line->AppendSwitch("disable-client-side-phishing-detection");
  command_line->AppendSwitch("no-pings");
}
