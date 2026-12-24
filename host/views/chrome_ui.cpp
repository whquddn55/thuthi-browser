#include "chrome_ui.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUrl>
#include <QTimer>
#include <QUrlQuery>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>

#include <QDebug>

#include "chrome_assets.h"
#include "include/cef_parser.h"
#include "include/cef_request.h"
#include "include/cef_resource_handler.h"
#include "include/cef_response.h"
#include "include/cef_scheme.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_helpers.h"

namespace {

std::mutex g_handler_mutex;
ChromeApiHandler g_api_handler;

// Runs |fn| on the CEF UI thread and waits for it to finish. Scheme/resource
// handlers execute on the IO thread while the tab model and CefWindow must be
// touched on the UI thread (the Qt main thread in this app).
// On timeout this returns false but |fn| still runs later, so |fn| must own
// everything it uses: capture by value or shared_ptr, never by reference.
bool RunOnUiThreadSync(const std::function<void()>& fn) {
  if (CefCurrentlyOn(TID_UI)) {
    fn();
    return true;
  }
  struct SyncTask : public CefTask {
    std::function<void()> work;
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;

    explicit SyncTask(std::function<void()> w) : work(std::move(w)) {}
    void Execute() override {
      work();
      {
        std::lock_guard<std::mutex> lock(mutex);
        done = true;
      }
      cv.notify_all();
    }
    IMPLEMENT_REFCOUNTING(SyncTask);
  };
  CefRefPtr<SyncTask> task = new SyncTask(fn);
  if (!CefPostTask(TID_UI, task)) {
    return false;
  }
  std::unique_lock<std::mutex> lock(task->mutex);
  return task->cv.wait_for(lock, std::chrono::milliseconds(1000),
                           [&task]() { return task->done; });
}

struct Asset {
  const char* path;
  const char* data;
  size_t size;
  const char* mime;
};

const Asset* FindAsset(const QString& path) {
  using namespace thuthi_assets;
  static const Asset kAssets[] = {
      {"/chrome.html", kChromeHtml, kChromeHtmlSize, "text/html"},
      {"/popup.html", kPopupHtml, kPopupHtmlSize, "text/html"},
      {"/newtab.html", kNewTabHtml, kNewTabHtmlSize, "text/html"},
      {"/settings.html", kSettingsHtml, kSettingsHtmlSize, "text/html"},
      {"/error.html", kErrorHtml, kErrorHtmlSize, "text/html"},
      {"/tokens.css", kTokensCss, kTokensCssSize, "text/css"},
  };
  for (const Asset& asset : kAssets) {
    if (path == QLatin1String(asset.path)) return &asset;
  }
  return nullptr;
}

class ChromeResourceHandler : public CefResourceHandler {
 public:
  bool Open(CefRefPtr<CefRequest> request,
            bool& handle_request,
            CefRefPtr<CefCallback> callback) override {
    handle_request = true;
    const QString url =
        QString::fromStdString(request->GetURL().ToString());
    QUrl parsed(url);
    const QString path = parsed.path();

    if (const Asset* asset = FindAsset(path)) {
      SetBody(std::string(asset->data, asset->size), asset->mime);
    } else if (path.startsWith("/api/")) {
      QJsonObject params;
      // URLSearchParams encodes spaces as "+", which QUrlQuery keeps literally.
      // A real plus sign always arrives as %2B.
      const QUrlQuery query(
          parsed.query(QUrl::FullyEncoded).replace('+', QLatin1String("%20")));
      for (const auto& item : query.queryItems(QUrl::FullyDecoded)) {
        params.insert(item.first, item.second);
      }
      QJsonObject reply;
      auto result = std::make_shared<QJsonObject>();
      const bool ok = RunOnUiThreadSync([path, params, result]() {
        std::lock_guard<std::mutex> lock(g_handler_mutex);
        if (g_api_handler) {
          *result = g_api_handler(path, params);
        } else {
          result->insert("ok", false);
          result->insert("error", "chrome api handler is not set");
        }
      });
      if (ok) reply = *result;
      if (!ok) {
        reply.insert("ok", false);
        reply.insert("error", "UI thread did not answer in time");
      } else if (!reply.contains("ok")) {
        reply.insert("ok", true);
      }
      const QByteArray bytes =
          QJsonDocument(reply).toJson(QJsonDocument::Compact);
      SetBody(std::string(bytes.constData(), bytes.size()),
              "application/json");
    } else if (path == "/favicon.ico") {
      status_ = 204;
      mime_ = "image/x-icon";
      body_.clear();
    } else {
      status_ = 404;
      mime_ = "text/plain; charset=utf-8";
      body_ = "not found";
    }
    return true;
  }

  bool ProcessRequest(CefRefPtr<CefRequest> request,
                      CefRefPtr<CefCallback> callback) override {
    bool handle_request = false;
    return Open(request, handle_request, callback);
  }

  void GetResponseHeaders(CefRefPtr<CefResponse> response,
                          int64_t& response_length,
                          CefString& redirectUrl) override {
    response->SetStatus(status_);
    response->SetMimeType(mime_);
    response->SetHeaderByName("Cache-Control", "no-store", true);
    response->SetHeaderByName("Access-Control-Allow-Origin", "*", true);
    response_length = static_cast<int64_t>(body_.size());
  }

  bool Skip(int64_t bytes_to_skip,
            int64_t& bytes_skipped,
            CefRefPtr<CefResourceSkipCallback> callback) override {
    const int64_t remaining =
        static_cast<int64_t>(body_.size()) - static_cast<int64_t>(offset_);
    const int64_t n = bytes_to_skip < remaining ? bytes_to_skip : remaining;
    offset_ += static_cast<size_t>(n < 0 ? 0 : n);
    bytes_skipped = n < 0 ? 0 : n;
    return true;
  }

  bool Read(void* data_out,
            int bytes_to_read,
            int& bytes_read,
            CefRefPtr<CefResourceReadCallback> callback) override {
    const size_t remaining = body_.size() - offset_;
    if (remaining == 0 || bytes_to_read <= 0) {
      bytes_read = 0;
      return false;
    }
    const size_t n = remaining < static_cast<size_t>(bytes_to_read)
                         ? remaining
                         : static_cast<size_t>(bytes_to_read);
    std::memcpy(data_out, body_.data() + offset_, n);
    offset_ += n;
    bytes_read = static_cast<int>(n);
    return true;
  }

  bool ReadResponse(void* data_out,
                    int bytes_to_read,
                    int& bytes_read,
                    CefRefPtr<CefCallback> callback) override {
    const size_t remaining = body_.size() - offset_;
    if (remaining == 0) {
      bytes_read = 0;
      return false;
    }
    const size_t n = remaining < static_cast<size_t>(bytes_to_read)
                         ? remaining
                         : static_cast<size_t>(bytes_to_read);
    std::memcpy(data_out, body_.data() + offset_, n);
    offset_ += n;
    bytes_read = static_cast<int>(n);
    return true;
  }

  void Cancel() override {}

 private:
  void SetBody(std::string body, const char* mime) {
    body_ = std::move(body);
    mime_ = mime;
    status_ = 200;
    offset_ = 0;
  }

  std::string body_;
  std::string mime_ = "text/plain; charset=utf-8";
  size_t offset_ = 0;
  int status_ = 200;
  IMPLEMENT_REFCOUNTING(ChromeResourceHandler);
};

class ChromeSchemeHandlerFactory : public CefSchemeHandlerFactory {
 public:
  CefRefPtr<CefResourceHandler> Create(CefRefPtr<CefBrowser> browser,
                                       CefRefPtr<CefFrame> frame,
                                       const CefString& scheme_name,
                                       CefRefPtr<CefRequest> request) override {
    return new ChromeResourceHandler();
  }
  IMPLEMENT_REFCOUNTING(ChromeSchemeHandlerFactory);
};

QString PartToQuery(ChromePart part) {
  switch (part) {
    case ChromePart::kTop:
      return "top";
    case ChromePart::kToolbar:
      return "toolbar";
    case ChromePart::kSidebar:
      return "sidebar";
  }
  return "top";
}

}  // namespace

void SetChromeApiHandler(ChromeApiHandler handler) {
  std::lock_guard<std::mutex> lock(g_handler_mutex);
  g_api_handler = std::move(handler);
}

void ClearChromeApiHandler() {
  std::lock_guard<std::mutex> lock(g_handler_mutex);
  g_api_handler = nullptr;
}

void RegisterChromeSchemeHandler() {
  CefRegisterSchemeHandlerFactory("thb", "chrome",
                                  new ChromeSchemeHandlerFactory());
}

ChromeUiView::ChromeUiView(ChromePart part, const QString& custom_url)
    : part_(part), custom_url_(custom_url) {}

void ChromeUiView::MakeTransparent() {
  if (!browser_) return;
  CefRefPtr<CefDictionaryValue> color = CefDictionaryValue::Create();
  for (const char* channel : {"r", "g", "b", "a"}) color->SetInt(channel, 0);
  CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
  params->SetDictionary("color", color);
  browser_->GetHost()->ExecuteDevToolsMethod(
      0, "Emulation.setDefaultBackgroundColorOverride", params);
}

void ChromeUiView::KeepKeyboardReady() {
  if (!browser_) return;
  CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
  params->SetBool("enabled", true);
  browser_->GetHost()->ExecuteDevToolsMethod(
      0, "Emulation.setFocusEmulationEnabled", params);
}

void ChromeUiView::CopyText(const QString& text) {
  if (!browser_) return;
  // execCommand('copy') needs a user gesture, which only DevTools can lend.
  const QByteArray json =
      QJsonDocument(QJsonArray{text}).toJson(QJsonDocument::Compact);
  CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
  params->SetString("expression",
                    "thbCopy(" + json.toStdString() + "[0])");
  params->SetBool("userGesture", true);
  browser_->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", params);
}

void ChromeUiView::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                             TerminationStatus status,
                                             int error_code,
                                             const CefString& error_string) {
  // Without this page there is no tab strip, toolbar or menu to recover with.
  qWarning("chrome UI process ended (%d), reloading", error_code);
  crashes_ = std::min(crashes_ + 1, 6);
  recovering_ = true;
  CefRefPtr<ChromeUiView> self = this;
  QTimer::singleShot(50 << crashes_, QCoreApplication::instance(),
                     [self, browser]() {
                       if (self->browser_) browser->Reload();
                     });
}

void ChromeUiView::OnDraggableRegionsChanged(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    const std::vector<CefDraggableRegion>& regions) {
  drag_regions_ = regions;
  if (drag_changed_) drag_changed_();
}

CefRefPtr<CefBrowserView> ChromeUiView::Create() {
  CefBrowserSettings settings;
  const bool popup = custom_url_.contains("popup.html");
  settings.background_color =
      popup ? 0 : CefColorSetARGB(255, 243, 243, 243);
  const QString url =
      custom_url_.isEmpty()
          ? QStringLiteral("thb://chrome/chrome.html?part=%1")
                .arg(PartToQuery(part_))
          : custom_url_;
  return CefBrowserView::CreateBrowserView(
      CefRefPtr<CefClient>(this), url.toStdString(), settings, nullptr,
      CefRequestContext::GetGlobalContext(),
      CefRefPtr<CefBrowserViewDelegate>(this));
}

CefSize ChromeUiView::GetPreferredSize(CefRefPtr<CefView> view) {
  switch (part_) {
    case ChromePart::kTop:
      return CefSize(1, 86 + (find_bar_ ? 40 : 0));
    case ChromePart::kToolbar:
      return CefSize(1, 46 + (find_bar_ ? 40 : 0));
    case ChromePart::kSidebar:
      return CefSize(224, 1);
  }
  return CefSize();
}

bool ChromeUiView::OnConsoleMessage(CefRefPtr<CefBrowser> browser,
                                    cef_log_severity_t level,
                                    const CefString& message,
                                    const CefString& source,
                                    int line) {
  qWarning("chrome UI console [%d] %s:%d %s", (int)level,
           source.ToString().c_str(), line, message.ToString().c_str());
  return false;
}

void ChromeUiView::ExecuteJavaScript(const QString& code) {
  if (browser_ && browser_->GetMainFrame()) {
    browser_->GetMainFrame()->ExecuteJavaScript(code.toStdString(),
                                                browser_->GetMainFrame()->GetURL(), 0);
  }
}

void ChromeUiView::Close() {
  if (browser_) {
    browser_->GetHost()->CloseBrowser(true);
  }
}

void ChromeUiView::OnAfterCreated(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  browser_ = browser;
  if (custom_url_.isEmpty()) KeepKeyboardReady();
}

bool ChromeUiView::OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                                 const CefKeyEvent& event,
                                 CefEventHandle os_event,
                                 bool* is_keyboard_shortcut) {
  return event.type == KEYEVENT_RAWKEYDOWN && event.windows_key_code == 27 &&
         escape_ && escape_();
}

void ChromeUiView::OnLoadEnd(CefRefPtr<CefBrowser> browser,
                             CefRefPtr<CefFrame> frame,
                             int httpStatusCode) {
  if (!recovering_ || !frame || !frame->IsMain()) return;
  recovering_ = false;
  if (recovered_) recovered_();
}

void ChromeUiView::OnLoadError(CefRefPtr<CefBrowser> browser,
                               CefRefPtr<CefFrame> frame,
                               ErrorCode errorCode,
                               const CefString& errorText,
                               const CefString& failedUrl) {
  qWarning("chrome UI load failed: %d %s %s", (int)errorCode,
           errorText.ToString().c_str(), failedUrl.ToString().c_str());
}

void ChromeUiView::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  if (browser_ && browser_->IsSame(browser)) {
    browser_ = nullptr;
  }
}

bool ChromeUiView::OnBeforePopup(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    int popup_id,
    const CefString& target_url,
    const CefString& target_frame_name,
    cef_window_open_disposition_t target_disposition,
    bool user_gesture,
    const CefPopupFeatures& popupFeatures,
    CefWindowInfo& windowInfo,
    CefRefPtr<CefClient>& client,
    CefBrowserSettings& settings,
    CefRefPtr<CefDictionaryValue>& extra_info,
    bool* no_javascript_access) {
  return true;
}
