#include "browser_tab.h"

#include <QTimer>

#include "browser_tabs.h"

#include "include/cef_request_context.h"
#include "include/wrapper/cef_helpers.h"

BrowserTab::BrowserTab(int id, BrowserTabs* manager)
    : QObject(manager), id_(id), manager_(manager) {
  target_id_ = QUuid::createUuid().toRfc4122().toHex().toUpper();
  const int envDelay = qEnvironmentVariableIntValue("CB_TAB_DISCARD_MS");
  if (envDelay > 0) {
    discardDelayMs_ = envDelay;
  } else if (qEnvironmentVariableIsSet("CB_TAB_DISCARD_MS")) {
    discardDelayMs_ = 0;  // explicitly disabled
  }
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
  if (target == "about:blank") {
    url_ = target;
  } else {
    url_ = target;
  }

  CefWindowInfo window_info;
  window_info.SetAsWindowless(parent);

  CefBrowserSettings settings;
  settings.background_color = CefColorSetARGB(255, 255, 255, 255);

  CefBrowserHost::CreateBrowser(window_info, this, target.toStdString(),
                                settings, nullptr,
                                CefRequestContext::GetGlobalContext());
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
  // Close the CefBrowser (frees its renderer process). The tab entry stays
  // with its url/title and recreates the browser when activated again.
  discardRequested_ = true;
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
  browser_->GetHost()->WasHidden(!active);
  if (active) {
    browser_->GetHost()->Invalidate(PET_VIEW);
    browser_->GetHost()->SetFocus(true);
  } else {
    startDiscardTimer();
  }
}

void BrowserTab::resizeView(int width, int height) {
  const int w = width > 0 ? width : 1;
  const int h = height > 0 ? height : 1;
  if (w == viewWidth_ && h == viewHeight_) {
    return;
  }
  viewWidth_ = w;
  viewHeight_ = h;
  if (browser_) {
    browser_->GetHost()->WasResized();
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

void BrowserTab::closeForGood() {
  closing_ = true;
  discardTimer_.stop();
  if (browser_) {
    browser_->GetHost()->CloseBrowser(true);
  } else {
    emit closed();
  }
}

void BrowserTab::GetViewRect(CefRefPtr<CefBrowser> browser, CefRect& rect) {
  rect = CefRect(0, 0, viewWidth_ > 0 ? viewWidth_ : 1,
                 viewHeight_ > 0 ? viewHeight_ : 1);
}

bool BrowserTab::GetScreenInfo(CefRefPtr<CefBrowser> browser,
                               CefScreenInfo& screen_info) {
  screen_info.device_scale_factor = 1.0f;
  screen_info.rect = CefRect(0, 0, viewWidth_, viewHeight_);
  screen_info.available_rect = screen_info.rect;
  return true;
}

void BrowserTab::OnPaint(CefRefPtr<CefBrowser> browser,
                         PaintElementType type,
                         const RectList& dirtyRects,
                         const void* buffer,
                         int width,
                         int height) {
  if (!buffer || width <= 0 || height <= 0) {
    return;
  }
  const QImage source(static_cast<const uchar*>(buffer), width, height,
                      width * 4, QImage::Format_ARGB32);
  if (type == PET_VIEW) {
    image_ = source.copy();
    if (active_) {
      emit frameUpdated();
    }
  } else if (type == PET_POPUP) {
    popupImage_ = source.copy();
    if (active_) {
      emit frameUpdated();
    }
  }
}

void BrowserTab::OnPopupShow(CefRefPtr<CefBrowser> browser, bool show) {
  popupVisible_ = show;
  if (!show) {
    popupImage_ = QImage();
  }
  emit frameUpdated();
}

void BrowserTab::OnPopupSize(CefRefPtr<CefBrowser> browser,
                             const CefRect& rect) {
  popupRect_ = rect;
}

void BrowserTab::OnAfterCreated(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  browser_ = browser;
  browser_creating_ = false;
  if (!devtools_registration_) {
    devtools_registration_ =
        browser_->GetHost()->AddDevToolsMessageObserver(
            CefRefPtr<CefDevToolsMessageObserver>(this));
  }
  browser_->GetHost()->WasResized();
  browser_->GetHost()->WasHidden(!active_);
  if (active_) {
    browser_->GetHost()->SetFocus(true);
  } else {
    startDiscardTimer();
  }
  discarded_ = false;
  emit metaChanged();
  emit browserReady();
}

void BrowserTab::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  if (!browser_ || !browser_->IsSame(browser)) {
    return;
  }
  devtools_registration_ = nullptr;
  browser_ = nullptr;
  browser_creating_ = false;
  image_ = QImage();
  popupImage_ = QImage();
  popupVisible_ = false;
  if (closing_) {
    emit closed();
    return;
  }
  if (discardRequested_) {
    discardRequested_ = false;
    discarded_ = true;
  }
  emit metaChanged();
  emit frameUpdated();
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
