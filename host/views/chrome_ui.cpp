#include "chrome_ui.h"

#include <QByteArray>
#include <QJsonDocument>
#include <QUrl>
#include <QUrlQuery>
#include <chrono>
#include <condition_variable>
#include <cstring>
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

    if (path == "/chrome.html" || path == "/") {
      SetBody(std::string(thuthi_assets::kChromeHtml,
                          thuthi_assets::kChromeHtmlSize),
              "text/html");
    } else if (path == "/newtab.html") {
      SetBody(std::string(thuthi_assets::kNewTabHtml,
                          thuthi_assets::kNewTabHtmlSize),
              "text/html");
    } else if (path == "/popup.html") {
      SetBody(std::string(thuthi_assets::kPopupHtml,
                          thuthi_assets::kPopupHtmlSize),
              "text/html");
    } else if (path == "/settings.html") {
      SetBody(std::string(thuthi_assets::kSettingsHtml,
                          thuthi_assets::kSettingsHtmlSize),
              "text/html");
    } else if (path.startsWith("/api/")) {
      QJsonObject params;
      const QUrlQuery query(parsed);
      for (const auto& item : query.queryItems(QUrl::FullyDecoded)) {
        params.insert(item.first, item.second);
      }
      QJsonObject reply;
      const bool ok = RunOnUiThreadSync([&]() {
        std::lock_guard<std::mutex> lock(g_handler_mutex);
        if (g_api_handler) {
          reply = g_api_handler(path, params);
        } else {
          reply.insert("ok", false);
          reply.insert("error", "chrome api handler is not set");
        }
      });
      if (!ok) {
        reply = QJsonObject();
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
    : part_(part),
      custom_url_(custom_url),
      focus_on_create_(custom_url.contains("popup.html")) {}

void ChromeUiView::FocusBrowser() {
  if (browser_) {
    browser_->GetHost()->SetFocus(false);
    browser_->GetHost()->SetFocus(true);
  }
}

void ChromeUiView::ClickAt(int x, int y) {
  if (!browser_) return;
  CefMouseEvent ev;
  ev.x = x;
  ev.y = y;
  browser_->GetHost()->SendMouseMoveEvent(ev, false);
  browser_->GetHost()->SendMouseClickEvent(ev, MBT_LEFT, false, 1);
  browser_->GetHost()->SendMouseClickEvent(ev, MBT_LEFT, true, 1);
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
      return CefSize(1, 86);
    case ChromePart::kToolbar:
      return CefSize(1, 46);
    case ChromePart::kSidebar:
      return CefSize(224, 1);
  }
  return CefSize();
}

bool ChromeUiView::OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                                 const CefKeyEvent& event,
                                 CefEventHandle os_event,
                                 bool* is_keyboard_shortcut) {
  return false;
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
  if (focus_on_create_) {
    browser_->GetHost()->SetFocus(true);
  }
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
    WindowOpenDisposition target_disposition,
    bool user_gesture,
    const CefPopupFeatures& popupFeatures,
    CefWindowInfo& windowInfo,
    CefRefPtr<CefClient>& client,
    CefBrowserSettings& settings,
    CefRefPtr<CefDictionaryValue>& extra_info,
    bool* no_javascript_access) {
  return true;
}
