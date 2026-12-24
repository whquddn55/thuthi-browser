#include "app.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QTimer>
#include <algorithm>

#include "include/cef_app.h"
#include "include/cef_command_line.h"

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

void BrowserApp::OnContextInitialized() {
  // Browser creation is driven by the Views window.
}

void BrowserApp::OnRegisterCustomSchemes(
    CefRawPtr<CefSchemeRegistrar> registrar) {
  // thb://chrome serves the embedded browser chrome UI (HTML/CSS/JS) and its
  // local control API. It is internal only: no TCP port and not reachable from
  // web pages in other schemes.
  registrar->AddCustomScheme(
      "thb", CEF_SCHEME_OPTION_STANDARD | CEF_SCHEME_OPTION_SECURE |
                 CEF_SCHEME_OPTION_DISPLAY_ISOLATED |
                 CEF_SCHEME_OPTION_CORS_ENABLED |
                 CEF_SCHEME_OPTION_FETCH_ENABLED);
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
