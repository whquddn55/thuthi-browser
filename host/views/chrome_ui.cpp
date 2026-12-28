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
#include "edit_menu.h"
#include "include/cef_image.h"
#include "include/cef_parser.h"
#include "include/cef_request.h"
#include "include/cef_resource_handler.h"
#include "include/cef_response.h"
#include "include/cef_scheme.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_helpers.h"

namespace {

constexpr int kUnusedKey = 0x87;  // F24

// |text| as an expression of a script.
QString JsString(const QString& text) {
  return QString::fromUtf8(QJsonDocument(QJsonArray{text})
                               .toJson(QJsonDocument::Compact)) +
         "[0]";
}

ChromeApiHandler g_api_handler;  // UI thread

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
      {"/agents.html", kAgentsHtml, kAgentsHtmlSize, "text/html"},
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
  ChromeResourceHandler(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefFrame> frame)
      : browser_id_(browser ? browser->GetIdentifier() : 0), frame_(frame) {}

  bool Open(CefRefPtr<CefRequest> request,
            bool& handle_request,
            CefRefPtr<CefCallback> callback) override {
    handle_request = true;
    const QString url =
        QString::fromStdString(request->GetURL().ToString());
    QUrl parsed(url);
    const QString path = parsed.path();

    if (const Asset* asset = FindAsset(path)) {
#if defined(Q_OS_MACOS)
      // The keys of the menu in mac/application_mac.mm.
      QByteArray text(asset->data, static_cast<qsizetype>(asset->size));
      for (const auto& [key, mac] :
           {std::pair{"Ctrl+H", "⌘Y"}, {"Ctrl+M", "⌥⌘M"},
            {"Ctrl+Shift+", "⇧⌘"}, {"Ctrl+", "⌘"}}) {
        text.replace(key, mac);
      }
      SetBody(text.toStdString(), asset->mime);
#else
      SetBody(std::string(asset->data, asset->size), asset->mime);
#endif
    } else if (path.startsWith("/api/") &&
               request->GetResourceType() != RT_XHR) {
      // Only for scripts of our pages. An address can be opened by a redirect
      // of any web site, at a moment when one of our pages is still shown.
      status_ = 403;
      mime_ = "text/plain; charset=utf-8";
      body_ = "not allowed";
    } else if (path.startsWith("/api/")) {
      QJsonObject params;
      // URLSearchParams encodes spaces as "+", which QUrlQuery keeps literally.
      // A real plus sign always arrives as %2B.
      const QUrlQuery query(
          parsed.query(QUrl::FullyEncoded).replace('+', QLatin1String("%20")));
      for (const auto& item : query.queryItems(QUrl::FullyDecoded)) {
        params.insert(item.first, item.second);
      }
      // Long or secret values come in the body: addresses end up in logs.
      const QJsonObject body = QJsonDocument::fromJson(PostedBody(request)).object();
      for (auto it = body.begin(); it != body.end(); ++it) {
        params.insert(it.key(), it.value());
      }
      QJsonObject reply;
      auto result = std::make_shared<QJsonObject>();
      const bool ok =
          RunOnUiThreadSync([id = browser_id_, frame = frame_, path, params,
                             result]() {
            // The engine keeps web pages away from here. Should one get past
            // it, this is the second lock.
            const bool ours =
                frame && frame->IsMain() &&
                frame->GetURL().ToString().rfind("thb://chrome/", 0) == 0;
            if (!ours) {
              result->insert("ok", false);
              result->insert("error", "not allowed");
            } else if (g_api_handler) {
              *result = g_api_handler(id, path, params);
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
  static QByteArray PostedBody(CefRefPtr<CefRequest> request) {
    CefRefPtr<CefPostData> data = request->GetPostData();
    if (!data) return QByteArray();
    CefPostData::ElementVector elements;
    data->GetElements(elements);
    QByteArray body;
    for (const CefRefPtr<CefPostDataElement>& element : elements) {
      if (element->GetType() != PDE_TYPE_BYTES) continue;
      const qsizetype start = body.size();
      body.resize(start + static_cast<qsizetype>(element->GetBytesCount()));
      element->GetBytes(element->GetBytesCount(), body.data() + start);
    }
    return body;
  }

  void SetBody(std::string body, const char* mime) {
    body_ = std::move(body);
    mime_ = mime;
    status_ = 200;
    offset_ = 0;
  }

  const int browser_id_;
  const CefRefPtr<CefFrame> frame_;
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
    return new ChromeResourceHandler(browser, frame);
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

namespace {
bool g_dark = false;
}

bool ChromeIsDark() { return g_dark; }
void SetChromeIsDark(bool dark) { g_dark = dark; }

// The same as in ui/chrome/tokens.css.
cef_color_t ChromeStripColor(bool dark) {
  return dark ? CefColorSetARGB(255, 0x17, 0x18, 0x1a)
              : CefColorSetARGB(255, 0xd0, 0xd3, 0xd7);
}
cef_color_t ChromeSurfaceColor(bool dark) {
  return dark ? CefColorSetARGB(255, 0x29, 0x2b, 0x2f)
              : CefColorSetARGB(255, 0xf7, 0xf8, 0xf9);
}

cef_color_t ChromeLineColor(bool dark) {
  return dark ? CefColorSetARGB(255, 0x40, 0x43, 0x49)
              : CefColorSetARGB(255, 0xd9, 0xdc, 0xe0);
}
cef_color_t ChromeTextColor(bool dark) {
  return dark ? CefColorSetARGB(255, 0xa9, 0xae, 0xb5)
              : CefColorSetARGB(255, 0x5c, 0x61, 0x67);
}

void SetAppIcon(CefRefPtr<CefWindow> window) {
#if !defined(Q_OS_MACOS)
  CefRefPtr<CefImage> icon = CefImage::CreateImage();
  if (!icon->AddPNG(1.0f, thuthi_assets::kIconPng,
                    thuthi_assets::kIconPngSize)) {
    return;
  }
  window->SetWindowIcon(icon);
  window->SetWindowAppIcon(icon);
#endif
}

void SetChromeApiHandler(ChromeApiHandler handler) {
  g_api_handler = std::move(handler);
}

void RegisterChromeSchemeHandler(CefRefPtr<CefRequestContext> context) {
  context->RegisterSchemeHandlerFactory("thb", "chrome",
                                        new ChromeSchemeHandlerFactory());
}

ChromeUiView::ChromeUiView(ChromePart part, bool is_private,
                           const QString& custom_url)
    : part_(part), is_private_(is_private), custom_url_(custom_url) {}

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
  // Copying needs a user gesture.
  ExecuteAsUser("thbCopy(" + JsString(text) + ")");
}

void ChromeUiView::CopyImage(const QByteArray& png) {
  ExecuteAsUser("thbCopyImage(\"" + QString::fromLatin1(png.toBase64()) +
                "\")");
}

namespace {
QStringList g_dragged_files;
enum FieldCommand { kPasteAndGo = MENU_ID_USER_FIRST };
}  // namespace

const QStringList& ChromeUiView::draggedFiles() { return g_dragged_files; }

bool ChromeUiView::OnDragEnter(CefRefPtr<CefBrowser> browser,
                               CefRefPtr<CefDragData> data,
                               DragOperationsMask mask) {
  g_dragged_files.clear();
  std::vector<CefString> paths;
  if (data->GetFilePaths(paths)) {
    for (const CefString& path : paths) {
      g_dragged_files.append(QString::fromStdString(path.ToString()));
    }
  }
  // Menus and panels have no use for anything.
  return !custom_url_.isEmpty();
}

void ChromeUiView::OnBeforeContextMenu(CefRefPtr<CefBrowser> browser,
                                       CefRefPtr<CefFrame> frame,
                                       CefRefPtr<CefContextMenuParams> params,
                                       CefRefPtr<CefMenuModel> model) {
  model->Clear();
  if (!(params->GetTypeFlags() & CM_TYPEFLAG_EDITABLE)) return;
  AddEditItems(params, model);
  // The address bar is in the first rows, below it may be the one for finding.
  const int toolbar_bottom = part_ == ChromePart::kTop ? 86 : 46;
  if (!custom_url_.isEmpty() || params->GetYCoord() >= toolbar_bottom) return;
  const int index = model->GetIndexOf(MENU_ID_PASTE_MATCH_STYLE);
  model->SetCommandIdAt(index, kPasteAndGo);
  model->SetLabelAt(index, "붙여넣고 이동");
}

bool ChromeUiView::OnContextMenuCommand(CefRefPtr<CefBrowser> browser,
                                        CefRefPtr<CefFrame> frame,
                                        CefRefPtr<CefContextMenuParams> params,
                                        int command_id, EventFlags event_flags) {
  if (command_id != kPasteAndGo) return false;
  ExecuteAsUser("window.thbPasteAndGo&&thbPasteAndGo()");
  return true;
}

void ChromeUiView::ForgetCopy(const QString& text) {
  if (!browser_) return;
  // The clipboard reads as empty in a page that nobody has used just now. This
  // key does nothing but count as use.
  CefKeyEvent key;
  key.type = KEYEVENT_RAWKEYDOWN;
  key.windows_key_code = kUnusedKey;
  browser_->GetHost()->SendKeyEvent(key);
  key.type = KEYEVENT_KEYUP;
  browser_->GetHost()->SendKeyEvent(key);
  ExecuteAsUser("thbForgetCopy(" + JsString(text) + ")");
}

bool ChromeUiView::OnShowPermissionPrompt(
    CefRefPtr<CefBrowser> browser, uint64_t prompt_id,
    const CefString& requesting_origin, uint32_t requested_permissions,
    CefRefPtr<CefPermissionPromptCallback> callback) {
  // Only our own pages are shown here, and all they need is the clipboard.
  callback->Continue(requested_permissions == CEF_PERMISSION_TYPE_CLIPBOARD
                         ? CEF_PERMISSION_RESULT_ACCEPT
                         : CEF_PERMISSION_RESULT_DENY);
  return true;
}


void ChromeUiView::ExecuteAsUser(const QString& code) {
  if (!browser_) return;
  // Only DevTools can lend a user gesture.
  CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
  params->SetString("expression", code.toStdString());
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
  const bool popup = custom_url_.contains("popup.html") ||
                     custom_url_.contains("agents.html");
  settings.background_color =
      popup ? 0 : ChromeSurfaceColor(is_private_ || ChromeIsDark());
  QString url =
      custom_url_.isEmpty()
          ? QStringLiteral("thb://chrome/chrome.html?part=%1")
                .arg(PartToQuery(part_))
          : custom_url_;
  if (is_private_) url += url.contains('?') ? "&private" : "?private";
  return CefBrowserView::CreateBrowserView(
      CefRefPtr<CefClient>(this), url.toStdString(), settings, nullptr,
      CefRequestContext::GetGlobalContext(),
      CefRefPtr<CefBrowserViewDelegate>(this));
}

CefSize ChromeUiView::GetPreferredSize(CefRefPtr<CefView> view) {
  const int bars = (find_bar_ ? 40 : 0) + (favorites_bar_ ? 34 : 0);
  switch (part_) {
    case ChromePart::kTop:
      return CefSize(1, 86 + bars);
    case ChromePart::kToolbar:
      return CefSize(1, 46 + bars);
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
