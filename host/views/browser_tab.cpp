#include "browser_tab.h"

#include <QDir>
#include <QFileInfo>
#include <QUrl>
#include <QJsonDocument>
#include <QJsonObject>
#include <utility>

#include "browser_tabs.h"
#include "include/base/cef_callback.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_image.h"
#include "include/cef_registration.h"
#include "include/cef_request_context.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_panel.h"
#include "include/views/cef_window.h"
#include "include/views/cef_window_delegate.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "url_util.h"

QString DownloadsDir() {
  const QString path = QDir::homePath() + "/Downloads";
  QDir().mkpath(path);
  return path;
}

BrowserTab::BrowserTab(int id, BrowserTabs* manager)
    : QObject(manager), id_(id), manager_(manager) {
  target_id_ = QUuid::createUuid().toRfc4122().toHex().toUpper();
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
  const QString target = NormalizeUrl(url);
  if (target.isEmpty()) {
    return;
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

void BrowserTab::setRestored(const QString& url, const QString& title,
                             const QString& favicon) {
  url_ = url;
  title_ = title;
  favicon_url_ = favicon;
  discarded_ = true;
}

void BrowserTab::toggleDevTools() {
  if (!browser_) return;
  CefRefPtr<CefBrowserHost> host = browser_->GetHost();
  if (host->HasDevTools()) {
    host->CloseDevTools();
  } else {
    host->ShowDevTools(CefWindowInfo(), nullptr, CefBrowserSettings(),
                       CefPoint());
  }
}

namespace {

class DevToolsWindow : public CefWindowDelegate {
 public:
  DevToolsWindow(CefRefPtr<CefBrowserView> view, const QString& page_title)
      : view_(view), title_("개발자 도구 - " + page_title) {}

  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    window->SetTitle(title_.toStdString());
    window->AddChildView(view_);
    window->Show();
    view_->RequestFocus();
  }
  void OnWindowDestroyed(CefRefPtr<CefWindow> window) override {
    view_ = nullptr;
  }
  bool CanClose(CefRefPtr<CefWindow> window) override {
    CefRefPtr<CefBrowser> browser = view_ ? view_->GetBrowser() : nullptr;
    return !browser || browser->GetHost()->TryCloseBrowser();
  }
  CefSize GetPreferredSize(CefRefPtr<CefView> view) override {
    return CefSize(1100, 720);
  }
  CefSize GetMinimumSize(CefRefPtr<CefView> view) override {
    return CefSize(400, 240);
  }
#if defined(OS_LINUX)
  bool GetLinuxWindowProperties(CefRefPtr<CefWindow> window,
                                CefLinuxWindowProperties& properties) override {
    CefString(&properties.wayland_app_id) = "thuthi-browser";
    CefString(&properties.wm_class_class) = "thuthi-browser";
    CefString(&properties.wm_class_name) = "thuthi-browser-devtools";
    CefString(&properties.wm_role_name) = "devtools";
    return true;
  }
#endif

 private:
  CefRefPtr<CefBrowserView> view_;
  const QString title_;
  IMPLEMENT_REFCOUNTING(DevToolsWindow);
};

}  // namespace

bool BrowserTab::DoClose(CefRefPtr<CefBrowser> browser) {
  if (closing_ || discardRequested_ || manager_->shuttingDown()) return false;
  // window.close(): the view has to leave the window before its browser goes,
  // or CEF closes the whole window. closeTabById() does that in order.
  const int tab_id = id_;
  BrowserTabs* manager = manager_;
  QMetaObject::invokeMethod(
      manager, [manager, tab_id]() { manager->closeTabById(tab_id); },
      Qt::QueuedConnection);
  return true;
}

namespace {

enum ContextCommand {
  kOpenLinkInNewTab = MENU_ID_USER_FIRST,
  kCopyLink,
  kSaveLink,
  kOpenImageInNewTab,
  kSaveImage,
  kCopyImageUrl,
  kSearchSelection,
  kPrintPage,
  kInspect,
};

}  // namespace

void BrowserTab::OnBeforeContextMenu(CefRefPtr<CefBrowser> browser,
                                     CefRefPtr<CefFrame> frame,
                                     CefRefPtr<CefContextMenuParams> params,
                                     CefRefPtr<CefMenuModel> model) {
  model->Clear();
  const auto separator = [&]() {
    if (model->GetCount() > 0 &&
        model->GetTypeAt(model->GetCount() - 1) != MENUITEMTYPE_SEPARATOR) {
      model->AddSeparator();
    }
  };
  const int type = params->GetTypeFlags();
  const int edit = params->GetEditStateFlags();
  const QString selection =
      QString::fromStdString(params->GetSelectionText().ToString()).trimmed();

  if (type & CM_TYPEFLAG_LINK) {
    model->AddItem(kOpenLinkInNewTab, "새 탭에서 링크 열기");
    model->AddItem(kSaveLink, "다른 이름으로 링크 저장");
    model->AddItem(kCopyLink, "링크 주소 복사");
  }
  if ((type & CM_TYPEFLAG_MEDIA) &&
      params->GetMediaType() == CM_MEDIATYPE_IMAGE) {
    separator();
    model->AddItem(kOpenImageInNewTab, "새 탭에서 이미지 열기");
    model->AddItem(kSaveImage, "이미지 저장");
    model->AddItem(kCopyImageUrl, "이미지 주소 복사");
  }
  if (type & CM_TYPEFLAG_EDITABLE) {
    separator();
    const auto add = [&](int id, const char* label, int flag) {
      model->AddItem(id, label);
      model->SetEnabled(id, (edit & flag) != 0);
    };
    add(MENU_ID_UNDO, "실행 취소", CM_EDITFLAG_CAN_UNDO);
    add(MENU_ID_REDO, "다시 실행", CM_EDITFLAG_CAN_REDO);
    model->AddSeparator();
    add(MENU_ID_CUT, "잘라내기", CM_EDITFLAG_CAN_CUT);
    add(MENU_ID_COPY, "복사", CM_EDITFLAG_CAN_COPY);
    add(MENU_ID_PASTE, "붙여넣기", CM_EDITFLAG_CAN_PASTE);
    add(MENU_ID_PASTE_MATCH_STYLE, "일반 텍스트로 붙여넣기",
        CM_EDITFLAG_CAN_PASTE);
    add(MENU_ID_SELECT_ALL, "모두 선택", CM_EDITFLAG_CAN_SELECT_ALL);
  } else if (!selection.isEmpty()) {
    separator();
    model->AddItem(MENU_ID_COPY, "복사");
  }
  if (!selection.isEmpty()) {
    QString shown = selection.simplified();
    if (shown.size() > 24) shown = shown.left(24) + QStringLiteral("…");
    shown.replace("&", "&&");
    model->AddItem(kSearchSelection,
                   QStringLiteral("‘%1’ 검색").arg(shown).toStdString());
  }
  if (model->GetCount() == 0) {
    model->AddItem(MENU_ID_BACK, "뒤로");
    model->SetEnabled(MENU_ID_BACK, browser->CanGoBack());
    model->AddItem(MENU_ID_FORWARD, "앞으로");
    model->SetEnabled(MENU_ID_FORWARD, browser->CanGoForward());
    model->AddItem(MENU_ID_RELOAD, "새로 고침");
    model->AddSeparator();
    model->AddItem(kPrintPage, "인쇄");
    model->AddItem(MENU_ID_VIEW_SOURCE, "페이지 소스 보기");
  }
  separator();
  model->AddItem(kInspect, "검사");
}

bool BrowserTab::OnContextMenuCommand(CefRefPtr<CefBrowser> browser,
                                      CefRefPtr<CefFrame> frame,
                                      CefRefPtr<CefContextMenuParams> params,
                                      int command_id,
                                      EventFlags event_flags) {
  const QString link = QString::fromStdString(params->GetLinkUrl().ToString());
  const QString source =
      QString::fromStdString(params->GetSourceUrl().ToString());
  TabOptions background;
  background.activate = false;
  background.agent = agentDriven();
  background.opener_id = id_;
  switch (command_id) {
    case kOpenLinkInNewTab:
      manager_->openTab(link, background);
      return true;
    case kCopyLink:
      manager_->requestCopy(link);
      return true;
    case kSaveLink:
      browser->GetHost()->StartDownload(params->GetLinkUrl());
      return true;
    case kOpenImageInNewTab:
      manager_->openTab(source, background);
      return true;
    case kSaveImage:
      browser->GetHost()->StartDownload(params->GetSourceUrl());
      return true;
    case kCopyImageUrl:
      manager_->requestCopy(source);
      return true;
    case kSearchSelection:
      manager_->requestSearch(
          QString::fromStdString(params->GetSelectionText().ToString())
              .simplified());
      return true;
    case kPrintPage:
      manager_->notifyShortcut("print");
      return true;
    case MENU_ID_VIEW_SOURCE:
      manager_->notifyShortcut("viewSource");
      return true;
    case kInspect:
      browser->GetHost()->ShowDevTools(
          CefWindowInfo(), nullptr, CefBrowserSettings(),
          CefPoint(params->GetXCoord(), params->GetYCoord()));
      return true;
  }
  return false;
}

namespace {

// True when putting the page to sleep would interrupt or lose something.
constexpr char kPageIsBusyJs[] = R"JS((() => {
  const all = (s) => [...document.querySelectorAll(s)];
  const search = (e) => e.type === 'search' || /^(q|query|search)/i.test(e.name) ||
      ['combobox', 'searchbox'].includes(e.getAttribute('role'));
  return all('video,audio').some((m) => !m.paused && !m.ended) ||
      all('textarea,input').some((e) => !search(e) &&
          (/^(checkbox|radio)$/.test(e.type) ? e.checked !== e.defaultChecked :
           /^(text|email|password|tel|url|number|textarea)$/.test(e.type) && e.value)) ||
      all('[contenteditable]').some((e) => e.isContentEditable && e.textContent.trim());
})())JS";

// Hands the answer to one DevTools call to |done|.
class DevToolsAnswer : public CefDevToolsMessageObserver {
 public:
  explicit DevToolsAnswer(std::function<void(int, const QByteArray&)> done)
      : done_(std::move(done)) {}
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser,
                              int message_id,
                              bool success,
                              const void* result,
                              size_t result_size) override {
    done_(message_id,
          success ? QByteArray(static_cast<const char*>(result),
                               static_cast<qsizetype>(result_size))
                  : QByteArray());
  }

 private:
  const std::function<void(int, const QByteArray&)> done_;
  IMPLEMENT_REFCOUNTING(DevToolsAnswer);
};

}  // namespace

void BrowserTab::startDiscardTimer() {
  const int delay = manager_->discardDelay();
  if (delay <= 0) {
    discardTimer_.stop();
    return;
  }
  if (pinned_ || agent_ || closing_ || !browser_ || active_) {
    return;
  }
  discardTimer_.start(delay);
}

void BrowserTab::onDiscardTimeout() {
  if (active_ || closing_ || pinned_ || !browser_) {
    return;
  }
  if (loading_ || !prompts_.isEmpty() || browser_->GetHost()->HasDevTools() ||
      manager_->hasRunningDownloads() || manager_->hasPopupsOf(id_)) {
    startDiscardTimer();
    return;
  }
  // The page itself knows best. Without an answer it stays awake.
  CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
  params->SetString("expression", kPageIsBusyJs);
  params->SetBool("returnByValue", true);
  busy_check_ = browser_->GetHost()->AddDevToolsMessageObserver(
      new DevToolsAnswer([this](int id, const QByteArray& result) {
        if (id != busy_check_id_) return;
        const QJsonValue busy = QJsonDocument::fromJson(result)
                                    .object()["result"]
                                    .toObject()["value"];
        QMetaObject::invokeMethod(
            this,
            [this, idle = busy.isBool() && !busy.toBool()]() {
              busy_check_ = nullptr;
              if (idle) {
                discard();
              } else {
                startDiscardTimer();
              }
            },
            Qt::QueuedConnection);
      }));
  busy_check_id_ = browser_->GetHost()->ExecuteDevToolsMethod(
      0, "Runtime.evaluate", params);
}

void BrowserTab::discard() {
  if (active_ || closing_ || pinned_ || !browser_) return;
  discardRequested_ = true;
  emit willDiscard();
  destroyView();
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

bool BrowserTab::Release() const {
  // Never deletes: BrowserTabs owns the object and frees it once it is both
  // closed and unreferenced. May run on any thread.
  BrowserTabs* manager = manager_;
  BrowserTab* self = const_cast<BrowserTab*>(this);
  const bool closing = closing_.load();
  if (ref_count_.fetch_sub(1) == 1 && closing) {
    QMetaObject::invokeMethod(
        manager, [manager, self]() { manager->reapTab(self); },
        Qt::QueuedConnection);
  }
  return false;
}

void DestroyBrowserView(CefRefPtr<CefBrowserView> view) {
  // Not right away: a RequestFocus() for the view may still be queued, and CEF
  // crashes when that runs on a view without a window. This queues up behind.
  CefPostTask(
      TID_UI,
      base::BindOnce(
          [](CefRefPtr<CefBrowserView> view) {
            if (!view->IsValid()) return;
            CefRefPtr<CefView> parent = view->GetParentView();
            CefRefPtr<CefPanel> panel = parent ? parent->AsPanel() : nullptr;
            if (panel) panel->RemoveChildView(view);
            // The engine only learns that a browser's window is gone when its
            // view is deleted as part of a view tree. CloseBrowser() on a
            // detached view, or just dropping the view, leaves the page running
            // forever. So it goes down with a panel of its own, and
            // OnBeforeClose follows.
            CefRefPtr<CefPanel> grave = CefPanel::CreatePanel(nullptr);
            grave->AddChildView(view);
          },
          view));
}

void BrowserTab::closeForGood() {
  closing_ = true;
  discardTimer_.stop();
  dismissPrompts();
  destroyView();
  if (!browser_) emit closed();
}

void BrowserTab::destroyView() {
  if (!browser_view_) return;
  DestroyBrowserView(browser_view_);
  browser_view_ = nullptr;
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

bool BrowserTab::OnSetFocus(CefRefPtr<CefBrowser> browser, FocusSource source) {
  // A page that finishes loading must not pull focus from the address bar, and
  // tabs behind the active one must never take it. ViewsWindow moves focus.
  return !active_ || source == FOCUS_SOURCE_NAVIGATION;
}

bool BrowserTab::OnBeforeDownload(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefDownloadItem> download_item,
    const CefString& suggested_name,
    CefRefPtr<CefBeforeDownloadCallback> callback) {
  if (!download_item || !callback) return false;
  QString name =
      QFileInfo(QString::fromStdString(suggested_name.ToString()).trimmed())
          .fileName();
  if (name.isEmpty()) name = "download";
  const QString dir_path = DownloadsDir();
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
  manager_->setDownloadCallback(download_item->GetId(),
                                state == "in_progress" ? callback : nullptr);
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

bool BrowserTab::OnKeyEvent(CefRefPtr<CefBrowser> browser,
                            const CefKeyEvent& event,
                            CefEventHandle os_event) {
  // Shortcuts are window accelerators (ViewsWindow::OnAccelerator). Escape is
  // only ours when the page did not use it.
  if (event.type == KEYEVENT_RAWKEYDOWN && event.windows_key_code == 27 &&
      loading_ && browser_) {
    browser_->StopLoad();
    return true;
  }
  return false;
}

void BrowserTab::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  if (!browser_ || !browser_->IsSame(browser)) {
    return;
  }
  browser_ = nullptr;
  browser_view_ = nullptr;
  browser_creating_ = false;
  busy_check_ = nullptr;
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
        this,
        [this]() {
          if (active_) setActive(true);  // chosen again in the meantime
          emit metaChanged();
        },
        Qt::QueuedConnection);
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
    cef_window_open_disposition_t target_disposition,
    bool user_gesture,
    const CefPopupFeatures& popupFeatures,
    CefWindowInfo& windowInfo,
    CefRefPtr<CefClient>& client,
    CefBrowserSettings& settings,
    CefRefPtr<CefDictionaryValue>& extra_info,
    bool* no_javascript_access) {
  // An agent's scripts always run without a gesture.
  if (!user_gesture && !agentDriven() && manager_->blockPopups()) return true;
  // Let CEF create the browser so window.opener keeps working; the resulting
  // view becomes a regular tab in OnPopupBrowserViewCreated.
  PendingPopup popup;
  popup.tab = manager_->preparePopup(
      this, QString::fromStdString(target_url.ToString()));
  popup.background = target_disposition == CEF_WOD_NEW_BACKGROUND_TAB;
  popups_.insert(popup_id, popup);
  client = CefRefPtr<CefClient>(popup.tab);
  settings.background_color = CefColorSetARGB(255, 255, 255, 255);
  return false;
}

void BrowserTab::OnBeforePopupAborted(CefRefPtr<CefBrowser> browser,
                                      int popup_id) {
  if (BrowserTab* tab = popups_.take(popup_id).tab) tab->deleteLater();
}

CefRefPtr<CefBrowserViewDelegate> BrowserTab::GetDelegateForPopupBrowserView(
    CefRefPtr<CefBrowserView> browser_view,
    const CefBrowserSettings& settings,
    CefRefPtr<CefClient> client,
    bool is_devtools) {
  for (const PendingPopup& popup : popups_) {
    if (static_cast<CefClient*>(popup.tab) == client.get()) return popup.tab;
  }
  return nullptr;  // DevTools gets its own default window.
}

bool BrowserTab::OnPopupBrowserViewCreated(
    CefRefPtr<CefBrowserView> browser_view,
    CefRefPtr<CefBrowserView> popup_browser_view,
    bool is_devtools) {
  if (is_devtools) {
    CefWindow::CreateTopLevelWindow(
        new DevToolsWindow(popup_browser_view, title_));
    return true;
  }
  // OnAfterCreated has not reached the new tab yet, so match by client.
  CefRefPtr<CefBrowser> created = popup_browser_view->GetBrowser();
  CefRefPtr<CefClient> client =
      created ? created->GetHost()->GetClient() : nullptr;
  for (auto it = popups_.begin(); it != popups_.end(); ++it) {
    BrowserTab* tab = it->tab;
    if (static_cast<CefClient*>(tab) != client.get()) continue;
    const bool activate = active_ && !agentDriven() && !it->background;
    popups_.erase(it);
    tab->browser_view_ = popup_browser_view;
    manager_->commitPopup(tab, activate);
    return true;
  }
  return false;
}

bool BrowserTab::OnOpenURLFromTab(CefRefPtr<CefBrowser> browser,
                                  CefRefPtr<CefFrame> frame,
                                  const CefString& target_url,
                                  cef_window_open_disposition_t target_disposition,
                                  bool user_gesture) {
  if (target_disposition == CEF_WOD_CURRENT_TAB) return false;
  TabOptions options;
  options.activate = active_ && !agentDriven() &&
                     target_disposition != CEF_WOD_NEW_BACKGROUND_TAB;
  options.agent = agentDriven();
  options.opener_id = id_;
  manager_->openTab(QString::fromStdString(target_url.ToString()), options);
  return true;
}

bool BrowserTab::GetAuthCredentials(CefRefPtr<CefBrowser> browser,
                                    const CefString& origin_url,
                                    bool isProxy,
                                    const CefString& host,
                                    int port,
                                    const CefString& realm,
                                    const CefString& scheme,
                                    CefRefPtr<CefAuthCallback> callback) {
  // Called on the IO thread. Agents answer logins over CDP (Fetch domain).
  if (agentDriven()) return false;
  TabPrompt prompt;
  prompt.kind = "auth";
  prompt.origin = QStringLiteral("%1:%2")
                      .arg(QString::fromStdString(host.ToString()))
                      .arg(port);
  prompt.items.append(QString::fromStdString(realm.ToString()));
  prompt.reply = [callback](bool ok, const QString& user,
                            const QString& password) {
    if (ok) {
      callback->Continue(user.toStdString(), password.toStdString());
    } else {
      callback->Cancel();
    }
  };
  const int tab_id = id_;
  BrowserTabs* manager = manager_;
  QMetaObject::invokeMethod(
      manager,
      [manager, tab_id, prompt]() {
        if (BrowserTab* tab = manager->tabById(tab_id)) {
          tab->addPrompt(prompt);
        } else {
          prompt.reply(false, QString(), QString());
        }
      },
      Qt::QueuedConnection);
  return true;
}

void BrowserTab::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                           TerminationStatus status,
                                           int error_code,
                                           const CefString& error_string) {
  dismissPrompts();
  const QString failed = url_;
  if (closing_ || failed.startsWith("thb://chrome/error.html")) return;
  const int tab_id = id_;
  BrowserTabs* manager = manager_;
  // Navigating from inside this callback would race the process teardown.
  QMetaObject::invokeMethod(
      manager,
      [manager, tab_id, failed]() {
        if (BrowserTab* tab = manager->tabById(tab_id)) {
          tab->refocus_ = true;
          tab->loadUrl("thb://chrome/error.html?kind=crash&url=" +
                       QString::fromLatin1(QUrl::toPercentEncoding(failed)));
        }
      },
      Qt::QueuedConnection);
}

namespace {

QStringList PermissionNames(uint32_t bits) {
  static const std::pair<uint32_t, const char*> kNames[] = {
      {CEF_PERMISSION_TYPE_CAMERA_STREAM, "카메라"},
      {CEF_PERMISSION_TYPE_MIC_STREAM, "마이크"},
      {CEF_PERMISSION_TYPE_GEOLOCATION, "위치"},
      {CEF_PERMISSION_TYPE_NOTIFICATIONS, "알림"},
      {CEF_PERMISSION_TYPE_CLIPBOARD, "클립보드 읽기"},
      {CEF_PERMISSION_TYPE_MIDI_SYSEX, "MIDI 기기"},
      {CEF_PERMISSION_TYPE_MULTIPLE_DOWNLOADS, "여러 파일 다운로드"},
      {CEF_PERMISSION_TYPE_POINTER_LOCK, "마우스 커서 고정"},
      {CEF_PERMISSION_TYPE_KEYBOARD_LOCK, "키보드 입력 고정"},
  };
  QStringList names;
  for (const auto& [bit, name] : kNames) {
    if (bits & bit) names.append(QString::fromUtf8(name));
  }
  if (names.isEmpty()) names.append(QStringLiteral("추가 권한"));
  return names;
}

}  // namespace

bool BrowserTab::OnRequestMediaAccessPermission(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    const CefString& requesting_origin,
    uint32_t requested_permissions,
    CefRefPtr<CefMediaAccessCallback> callback) {
  if (agentDriven()) return false;
  TabPrompt prompt;
  prompt.kind = "permission";
  prompt.origin = QString::fromStdString(requesting_origin.ToString());
  if (requested_permissions & (CEF_MEDIA_PERMISSION_DEVICE_VIDEO_CAPTURE)) {
    prompt.items.append(QStringLiteral("카메라"));
  }
  if (requested_permissions & (CEF_MEDIA_PERMISSION_DEVICE_AUDIO_CAPTURE)) {
    prompt.items.append(QStringLiteral("마이크"));
  }
  if (requested_permissions & (CEF_MEDIA_PERMISSION_DESKTOP_VIDEO_CAPTURE |
                               CEF_MEDIA_PERMISSION_DESKTOP_AUDIO_CAPTURE)) {
    prompt.items.append(QStringLiteral("화면 공유"));
  }
  prompt.reply = [callback, requested_permissions](bool ok, const QString&,
                                                   const QString&) {
    if (ok) {
      callback->Continue(requested_permissions);
    } else {
      callback->Cancel();
    }
  };
  addPrompt(prompt);
  return true;
}

bool BrowserTab::OnShowPermissionPrompt(
    CefRefPtr<CefBrowser> browser,
    uint64_t prompt_id,
    const CefString& requesting_origin,
    uint32_t requested_permissions,
    CefRefPtr<CefPermissionPromptCallback> callback) {
  if (agentDriven()) return false;
  TabPrompt prompt;
  prompt.kind = "permission";
  prompt.origin = QString::fromStdString(requesting_origin.ToString());
  prompt.items = PermissionNames(requested_permissions);
  prompt.cef_id = prompt_id;
  prompt.reply = [callback](bool ok, const QString&, const QString&) {
    callback->Continue(ok ? CEF_PERMISSION_RESULT_ACCEPT
                          : CEF_PERMISSION_RESULT_DENY);
  };
  addPrompt(prompt);
  return true;
}

void BrowserTab::OnDismissPermissionPrompt(
    CefRefPtr<CefBrowser> browser,
    uint64_t prompt_id,
    cef_permission_request_result_t result) {
  const auto removed = prompts_.removeIf([prompt_id](const TabPrompt& p) {
    return p.cef_id != 0 && p.cef_id == prompt_id;
  });
  if (removed > 0) emit promptsChanged();
}

void BrowserTab::addPrompt(TabPrompt prompt) {
  prompt.id = next_prompt_id_++;
  prompts_.append(prompt);
  emit promptsChanged();
}

void BrowserTab::answerPrompt(int promptId, bool ok, const QString& user,
                              const QString& password) {
  for (int i = 0; i < prompts_.size(); ++i) {
    if (prompts_.at(i).id != promptId) continue;
    const TabPrompt prompt = prompts_.takeAt(i);
    prompt.reply(ok, user, password);
    emit promptsChanged();
    return;
  }
}

void BrowserTab::dismissPrompts() {
  if (prompts_.isEmpty()) return;
  const QList<TabPrompt> pending = std::exchange(prompts_, {});
  for (const TabPrompt& prompt : pending) {
    prompt.reply(false, QString(), QString());
  }
  emit promptsChanged();
}

void BrowserTab::OnLoadingStateChange(CefRefPtr<CefBrowser> browser,
                                      bool isLoading,
                                      bool canGoBack,
                                      bool canGoForward) {
  // Fires as soon as a navigation starts, before the server answers.
  loading_ = isLoading;
  emit metaChanged();
}

void BrowserTab::OnLoadStart(CefRefPtr<CefBrowser> browser,
                             CefRefPtr<CefFrame> frame,
                             TransitionType transition_type) {
  if (frame && frame->IsMain()) {
    url_ = frame->GetURL().ToString().c_str();
    emit metaChanged();
  }
}

void BrowserTab::OnLoadEnd(CefRefPtr<CefBrowser> browser,
                           CefRefPtr<CefFrame> frame,
                           int httpStatusCode) {
  if (frame && frame->IsMain()) {
    url_ = frame->GetURL().ToString().c_str();
    emit metaChanged();
    // Not on "loading stopped": the crash itself reports that as well.
    if (refocus_ && url_.startsWith("thb://chrome/error.html")) {
      refocus_ = false;
      emit focusLost();
    }
  }
}

void BrowserTab::OnAddressChange(CefRefPtr<CefBrowser> browser,
                                 CefRefPtr<CefFrame> frame,
                                 const CefString& url) {
  if (!frame || !frame->IsMain()) return;
  const QString next = QString::fromStdString(url.ToString());
  if (next == url_) return;
  url_ = next;
  emit metaChanged();
}

void BrowserTab::OnFullscreenModeChange(CefRefPtr<CefBrowser> browser,
                                        bool fullscreen) {
  if (active_) emit fullscreenRequested(fullscreen);
}

void BrowserTab::OnTitleChange(CefRefPtr<CefBrowser> browser,
                               const CefString& title) {
  title_ = title.ToString().c_str();
  emit metaChanged();
}

void BrowserTab::OnFaviconURLChange(
    CefRefPtr<CefBrowser> browser,
    const std::vector<CefString>& icon_urls) {
  // The chrome page cannot load icons itself: requests from it to local
  // servers are blocked, and http icons are mixed content. Fetch the image in
  // the tab's own context and hand it over as data.
  class IconCallback : public CefDownloadImageCallback {
   public:
    IconCallback(BrowserTabs* manager, int tab_id, int request)
        : manager_(manager), tab_id_(tab_id), request_(request) {}
    void OnDownloadImageFinished(const CefString& image_url,
                                 int http_status_code,
                                 CefRefPtr<CefImage> image) override {
      BrowserTab* tab = manager_->tabById(tab_id_);
      if (!tab || tab->favicon_request_ != request_) return;
      QString data;
      int width = 0;
      int height = 0;
      CefRefPtr<CefBinaryValue> png =
          image && !image->IsEmpty()
              ? image->GetAsPNG(1.0f, true, width, height)
              : nullptr;
      if (png && png->GetSize() > 0) {
        QByteArray bytes(static_cast<qsizetype>(png->GetSize()), Qt::Uninitialized);
        png->GetData(bytes.data(), bytes.size(), 0);
        data = "data:image/png;base64," + QString::fromLatin1(bytes.toBase64());
      }
      if (tab->favicon_url_ == data) return;
      tab->favicon_url_ = data;
      emit tab->metaChanged();
    }

   private:
    BrowserTabs* manager_;
    int tab_id_;
    int request_;
    IMPLEMENT_REFCOUNTING(IconCallback);
  };

  ++favicon_request_;
  favicon_source_.clear();
  for (const CefString& url : icon_urls) {
    if (url.empty()) continue;
    favicon_source_ = QString::fromStdString(url.ToString());
    browser->GetHost()->DownloadImage(
        url, true, 32, false, new IconCallback(manager_, id_, favicon_request_));
    return;
  }
  if (!favicon_url_.isEmpty()) {
    favicon_url_.clear();
    emit metaChanged();
  }
}
