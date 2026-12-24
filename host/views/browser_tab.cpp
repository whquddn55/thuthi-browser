#include "browser_tab.h"

#include <QDir>
#include <QFileInfo>

#include "browser_tabs.h"
#include "include/cef_request_context.h"
#include "include/wrapper/cef_helpers.h"

BrowserTab::BrowserTab(int id, BrowserTabs* manager)
    : QObject(manager), id_(id), manager_(manager) {
  target_id_ = QUuid::createUuid().toRfc4122().toHex().toUpper();
  // Background-tab discard is disabled in the Views edition until the
  // hidden CefBrowserView close path is fixed: closing a hidden view either
  // stalls (detached) or tears down the window's Views tree (attached).
  // CB_TAB_DISCARD_MS is ignored here for now (kept for the QML edition).
  discardDelayMs_ = 0;
  discardTimer_.setSingleShot(true);
  connect(&discardTimer_, &QTimer::timeout, this,
          &BrowserTab::onDiscardTimeout);
}

BrowserTab::~BrowserTab() {
  discardTimer_.stop();
  if (browser_) {
    browser_->GetHost()->CloseBrowser(true);
    browser_ = nullptr;
  }
  browser_view_ = nullptr;
}

void BrowserTab::createBrowser(CefWindowHandle parent,
                               int width,
                               int height,
                               const QString& url) {
  if (browser_ || browser_creating_ || closing_) {
    return;
  }
  browser_creating_ = true;
  parentHandle_ = parent;
  viewWidth_ = width > 0 ? width : 1024;
  viewHeight_ = height > 0 ? height : 700;
  QString target = url.trimmed();
  if (target.isEmpty()) {
    target = "about:blank";
  }
  pendingUrl_ = target;
  url_ = target;

  CefBrowserSettings settings;
  settings.background_color = CefColorSetARGB(255, 255, 255, 255);

  browser_view_ = CefBrowserView::CreateBrowserView(
      CefRefPtr<CefClient>(this), target.toStdString(), settings, nullptr,
      CefRequestContext::GetGlobalContext(),
      CefRefPtr<CefBrowserViewDelegate>(this));
}

void BrowserTab::loadUrl(const QString& url) {
  QString target = url.trimmed();
  if (target.isEmpty()) {
    return;
  }
  if (!target.contains("://")) {
    target.prepend("https://");
  }
  url_ = target;
  pendingUrl_ = target;
  discardTimer_.stop();
  if (!browser_) {
    discarded_ = false;
    createBrowser(parentHandle_, viewWidth_, viewHeight_, target);
    return;
  }
  if (browser_->GetMainFrame()) {
    browser_->GetMainFrame()->LoadURL(target.toStdString());
  }
}

void BrowserTab::startDiscardTimer() {
  if (pinned_ || closing_ || discardDelayMs_ <= 0 || !browser_ || active_) {
    return;
  }
  discardTimer_.start(discardDelayMs_);
}

void BrowserTab::onDiscardTimeout() {
  if (active_ || closing_ || pinned_ || !browser_) {
    return;
  }
  discardRequested_ = true;
  emit willDiscard();
  browser_->GetHost()->CloseBrowser(true);
}

void BrowserTab::setActive(bool active) {
  active_ = active;
  if (active) {
    discardTimer_.stop();
  }
  if (!browser_) {
    if (active && discarded_ && !closing_) {
      discarded_ = false;
      createBrowser(parentHandle_, viewWidth_, viewHeight_, url_);
    }
    return;
  }
  if (!active) {
    startDiscardTimer();
  }
}

void BrowserTab::closeForGood() {
  closing_ = true;
  discardTimer_.stop();
  if (browser_) {
    browser_->GetHost()->CloseBrowser(true);
  } else {
    emit closed();
  }
}

void BrowserTab::setPinned(bool pinned) {
  pinned_ = pinned;
  if (pinned_) {
    discardTimer_.stop();
  } else if (!active_) {
    startDiscardTimer();
  }
}

void BrowserTab::ensureBrowser() {
  if (browser_ || browser_creating_ || closing_) {
    return;
  }
  discardTimer_.stop();
  discarded_ = false;
  createBrowser(parentHandle_, viewWidth_, viewHeight_, url_);
}

void BrowserTab::OnAfterCreated(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  browser_ = browser;
  browser_creating_ = false;
  if (!browser_view_) {
    browser_view_ = CefBrowserView::GetForBrowser(browser);
  }
  if (!devtools_registration_) {
    devtools_registration_ =
        browser_->GetHost()->AddDevToolsMessageObserver(
            CefRefPtr<CefDevToolsMessageObserver>(this));
  }
  discarded_ = false;
  if (!active_) {
    startDiscardTimer();
  }
  emit metaChanged();
  emit browserReady();
}

void BrowserTab::OnGotFocus(CefRefPtr<CefBrowser> browser) {
  emit focusGained();
}

bool BrowserTab::OnBeforeDownload(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefDownloadItem> download_item,
    const CefString& suggested_name,
    CefRefPtr<CefBeforeDownloadCallback> callback) {
  if (!download_item || !callback) return false;
  QString name = QString::fromStdString(suggested_name.ToString()).trimmed();
  if (name.isEmpty()) name = "download";
  const QString dir_path = QDir::homePath() + "/Downloads";
  QDir().mkpath(dir_path);
  const QFileInfo fi(name);
  const QString base = fi.completeBaseName().isEmpty() ? "download" : fi.completeBaseName();
  const QString suffix = fi.suffix();
  QString candidate = QDir(dir_path).filePath(name);
  int n = 1;
  while (QFileInfo::exists(candidate)) {
    const QString numbered = QStringLiteral("%1 (%2)").arg(base).arg(n++);
    candidate = QDir(dir_path).filePath(
        suffix.isEmpty() ? numbered : numbered + "." + suffix);
  }
  manager_->updateDownload(download_item->GetId(), QFileInfo(candidate).fileName(),
                           candidate, "in_progress", 0, 0);
  callback->Continue(candidate.toStdString(), false);
  return true;
}

void BrowserTab::OnDownloadUpdated(CefRefPtr<CefBrowser> browser,
                                   CefRefPtr<CefDownloadItem> download_item,
                                   CefRefPtr<CefDownloadItemCallback> callback) {
  if (!download_item) return;
  QString state = "in_progress";
  if (download_item->IsComplete()) state = "completed";
  else if (download_item->IsCanceled()) state = "canceled";
  const QString path = QString::fromStdString(download_item->GetFullPath().ToString());
  manager_->updateDownload(download_item->GetId(), QString(), path, state,
                           download_item->GetReceivedBytes(),
                           download_item->GetTotalBytes());
}

void BrowserTab::OnFindResult(CefRefPtr<CefBrowser> browser,
                              int identifier,
                              int count,
                              const CefRect& selectionRect,
                              int activeMatchOrdinal,
                              bool finalUpdate) {
  emit findResult(count, activeMatchOrdinal, finalUpdate);
}

void BrowserTab::OnPrintStart(CefRefPtr<CefBrowser> browser) {}

void BrowserTab::OnPrintSettings(CefRefPtr<CefBrowser> browser,
                                 CefRefPtr<CefPrintSettings> settings,
                                 bool get_defaults) {}

bool BrowserTab::OnPrintDialog(
    CefRefPtr<CefBrowser> browser,
    bool has_selection,
    CefRefPtr<CefPrintDialogCallback> callback) {
  return false;
}

bool BrowserTab::OnPrintJob(CefRefPtr<CefBrowser> browser,
                            const CefString& document_name,
                            const CefString& pdf_file_path,
                            CefRefPtr<CefPrintJobCallback> callback) {
  return false;
}

void BrowserTab::OnPrintReset(CefRefPtr<CefBrowser> browser) {}

CefSize BrowserTab::GetPdfPaperSize(CefRefPtr<CefBrowser> browser,
                                    int device_units_per_inch) {
  // A4 portrait (210 x 297 mm) in device units.
  const double dpi = device_units_per_inch > 0 ? device_units_per_inch : 96.0;
  return CefSize(static_cast<int>(8.27 * dpi), static_cast<int>(11.69 * dpi));
}

bool BrowserTab::OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                               const CefKeyEvent& event,
                               CefEventHandle os_event,
                               bool* is_keyboard_shortcut) {
  if (event.type != KEYEVENT_RAWKEYDOWN && event.type != KEYEVENT_KEYDOWN) {
    return false;
  }
  const bool ctrl = (event.modifiers & EVENTFLAG_CONTROL_DOWN) != 0;
  const bool alt = (event.modifiers & EVENTFLAG_ALT_DOWN) != 0;
  const int key = event.windows_key_code;
  QString shortcut;
  if (ctrl && !alt && key == 'T') shortcut = "newTab";
  else if (ctrl && !alt && key == 'W') shortcut = "closeTab";
  else if (ctrl && !alt && key == 'L') shortcut = "focusAddress";
  else if (ctrl && !alt && key == 'R') shortcut = "reload";
  else if (ctrl && !alt && key == 'F') shortcut = "find";
  else if (ctrl && !alt && key == 'P') shortcut = "print";
  else if (alt && !ctrl && key == 37) shortcut = "back";
  else if (alt && !ctrl && key == 39) shortcut = "forward";
  else if (key == 116) shortcut = "reload";   // F5
  else if (key == 122) shortcut = "fullscreen";  // F11
  if (shortcut.isEmpty()) return false;
  manager_->notifyShortcut(shortcut);
  if (is_keyboard_shortcut) *is_keyboard_shortcut = true;
  return true;
}

void BrowserTab::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  if (!browser_ || !browser_->IsSame(browser)) {
    return;
  }
  devtools_registration_ = nullptr;
  browser_ = nullptr;
  browser_view_ = nullptr;
  browser_creating_ = false;
  if (closing_) {
    emit closed();
    return;
  }
  if (discardRequested_) {
    discardRequested_ = false;
    discarded_ = true;
    // Do not touch the Views tree from inside CEF's close callback; let the
    // UI reconcile on the next event-loop turn.
    QMetaObject::invokeMethod(
        this, [this]() { emit metaChanged(); }, Qt::QueuedConnection);
    return;
  }
  emit metaChanged();
}

bool BrowserTab::OnBeforePopup(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    int popup_id,
    const CefString& target_url,
    const CefString& target_frame_name,
    WindowOpenDisposition target_disposition,
    bool user_gesture,
    const CefPopupFeatures& popupFeatures,
    CefWindowInfo& windowInfo,
    CefRefPtr<CefClient>& client,
    CefBrowserSettings& settings,
    CefRefPtr<CefDictionaryValue>& extra_info,
    bool* no_javascript_access) {
  if (browser_ && !target_url.empty()) {
    browser_->GetMainFrame()->LoadURL(target_url);
  }
  return true;
}

void BrowserTab::OnLoadStart(CefRefPtr<CefBrowser> browser,
                             CefRefPtr<CefFrame> frame,
                             TransitionType transition_type) {
  if (frame && frame->IsMain()) {
    loading_ = true;
    url_ = frame->GetURL().ToString().c_str();
    emit metaChanged();
  }
}

void BrowserTab::OnLoadEnd(CefRefPtr<CefBrowser> browser,
                           CefRefPtr<CefFrame> frame,
                           int httpStatusCode) {
  if (frame && frame->IsMain()) {
    loading_ = false;
    url_ = frame->GetURL().ToString().c_str();
    emit metaChanged();
  }
}

void BrowserTab::OnTitleChange(CefRefPtr<CefBrowser> browser,
                               const CefString& title) {
  title_ = title.ToString().c_str();
  emit metaChanged();
}

void BrowserTab::OnFaviconURLChange(
    CefRefPtr<CefBrowser> browser,
    const std::vector<CefString>& icon_urls) {
  QString next;
  for (const CefString& url : icon_urls) {
    const QString s = QString::fromStdString(url.ToString());
    if (!s.isEmpty()) {
      next = s;
      break;
    }
  }
  if (favicon_url_ == next) return;
  favicon_url_ = next;
  emit metaChanged();
}

void BrowserTab::OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser,
                                        int message_id,
                                        bool success,
                                        const void* result,
                                        size_t result_size) {
  QByteArray bytes;
  if (result && result_size > 0) {
    bytes = QByteArray(static_cast<const char*>(result),
                       static_cast<int>(result_size));
  }
  emit devToolsMethodResult(message_id, success, bytes);
}

void BrowserTab::OnDevToolsEvent(CefRefPtr<CefBrowser> browser,
                                 const CefString& method,
                                 const void* params,
                                 size_t params_size) {
  QByteArray bytes;
  if (params && params_size > 0) {
    bytes = QByteArray(static_cast<const char*>(params),
                       static_cast<int>(params_size));
  }
  emit devToolsEvent(QString::fromStdString(method.ToString()), bytes);
}
