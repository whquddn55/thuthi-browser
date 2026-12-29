#include "browser_tab.h"

#include <QDir>
#include <QFileInfo>
#include <QUrl>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <algorithm>
#include <utility>

#include "all_tabs.h"
#include "ask_engine.h"
#include "browser_tabs.h"
#include "chrome_ui.h"
#include "edit_menu.h"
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
#include "page_script.h"
#include "phone_link.h"
#include "site_data.h"
#include "url_util.h"
#include "user_data.h"
#include "vault.h"

BrowserTab::BrowserTab(int id, BrowserTabs* manager)
    : QObject(manager), id_(id), manager_(manager) {
  target_id_ = QUuid::createUuid().toRfc4122().toHex().toUpper();
  discardTimer_.setSingleShot(true);
  connect(&discardTimer_, &QTimer::timeout, this,
          &BrowserTab::onDiscardTimeout);
  sound_timer_.setInterval(1000);
  connect(&sound_timer_, &QTimer::timeout, this, &BrowserTab::checkSound);
  forget_login_.setSingleShot(true);
  forget_login_.setInterval(5 * 60 * 1000);
  connect(&forget_login_, &QTimer::timeout, this, [this]() {
    trying_login_.reset();
    forgetMadeLogin();
  });
}

BrowserTab::~BrowserTab() {
  discardTimer_.stop();
  if (browser_) {
    browser_->GetHost()->CloseBrowser(true);
    browser_ = nullptr;
  }
  browser_view_ = nullptr;
}

void BrowserTab::setManager(BrowserTabs* manager) {
  manager_ = manager;
  setParent(manager);
}

namespace {
cef_color_t PageBackground(bool ours) {
  return ours ? ChromeSurfaceColor(ChromeIsDark())
              : CefColorSetARGB(255, 255, 255, 255);
}
}  // namespace

void BrowserTab::changeBackground(bool ours) {
  if (behind_ours_ == ours || !browser_) return;
  behind_ours_ = ours;
  const cef_color_t color = PageBackground(ours);
  CefRefPtr<CefDictionaryValue> rgba = CefDictionaryValue::Create();
  rgba->SetInt("r", CefColorGetR(color));
  rgba->SetInt("g", CefColorGetG(color));
  rgba->SetInt("b", CefColorGetB(color));
  CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
  params->SetDictionary("color", rgba);
  browser_->GetHost()->ExecuteDevToolsMethod(
      0, "Emulation.setDefaultBackgroundColorOverride", params);
}

void BrowserTab::createBrowser(const QString& url) {
  if (browser_ || browser_creating_ || closing_) {
    return;
  }
  browser_creating_ = true;
  QString target = url.trimmed();
  if (target.isEmpty()) {
    target = "about:blank";
  }
  pendingUrl_ = target;
  url_ = target;

  CefBrowserSettings settings;
  // Web pages expect white, pages of ours must not flash.
  behind_ours_ = target.startsWith("thb://");
  settings.background_color = PageBackground(behind_ours_);

  browser_view_ = CefBrowserView::CreateBrowserView(
      CefRefPtr<CefClient>(this), target.toStdString(), settings, nullptr,
      AllTabs::instance()->context(manager_->isPrivate()),
      CefRefPtr<CefBrowserViewDelegate>(this));
}

void BrowserTab::loadUrl(const QString& url) {
  const QString target = NormalizeUrl(url);
  if (target.isEmpty()) {
    return;
  }
  url_ = target;
  asked_ = true;
  pendingUrl_ = target;
  discardTimer_.stop();
  if (!browser_) {
    discarded_ = false;
    createBrowser(target);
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

// Notes the address of every page the tab can go back or forward to.
class EntryList : public CefNavigationEntryVisitor {
 public:
  bool Visit(CefRefPtr<CefNavigationEntry> entry,
             bool current,
             int index,
             int total) override {
    if (current) at = urls.size();
    urls.append(QString::fromStdString(entry->GetURL().ToString()));
    titles.append(QString::fromStdString(entry->GetTitle().ToString()));
    return true;
  }

  QStringList urls;
  QStringList titles;
  int at = -1;

 private:
  IMPLEMENT_REFCOUNTING(EntryList);
};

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
  AllTabs* all = AllTabs::instance();
  QMetaObject::invokeMethod(
      all,
      [all, tab_id]() {
        if (BrowserTabs* window = all->windowOfTab(tab_id)) {
          window->closeTabById(tab_id);
        }
      },
      Qt::QueuedConnection);
  return true;
}

namespace {

// A message for the script in |frame|, see ui/page/page.js.
void Tell(CefRefPtr<CefFrame> frame, const QString& kind,
          const QString& value) {
  if (!frame || !frame->IsValid()) return;
  CefRefPtr<CefProcessMessage> message = CefProcessMessage::Create(kPageMessage);
  message->GetArgumentList()->SetString(0, kind.toStdString());
  message->GetArgumentList()->SetString(1, value.toStdString());
  frame->SendProcessMessage(PID_RENDERER, message);
}

enum ContextCommand {
  kOpenLinkInNewTab = MENU_ID_USER_FIRST,
  kOpenLinkInWindow,
  kOpenLinkPrivately,
  kCopyLink,
  kSaveLink,
  kOpenImageInNewTab,
  kSaveImage,
  kCopyImage,
  kCopyImageUrl,
  kSearchImage,
  kLoopMedia,
  kShowMediaControls,
  kPictureInPicture,
  kOpenMediaInNewTab,
  kSaveMedia,
  kCopyMediaUrl,
  kSearchSelection,
  kSavePage,
  kPrintPage,
  kCapturePage,
  kTranslatePage,
  kSendLinkToPhone,
  kSendPageToPhone,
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
  const bool to_phone = PhoneLink::instance()->linked() && !manager_->isPrivate();
  const int type = params->GetTypeFlags();
  const QString selection =
      QString::fromStdString(params->GetSelectionText().ToString()).trimmed();

  if (type & CM_TYPEFLAG_LINK) {
    model->AddItem(kOpenLinkInNewTab, "새 탭에서 링크 열기");
    model->AddItem(kOpenLinkInWindow, "새 창에서 링크 열기");
    if (!manager_->isPrivate()) {
      model->AddItem(kOpenLinkPrivately, "시크릿 창에서 링크 열기");
    }
    model->AddItem(kSaveLink, "다른 이름으로 링크 저장");
    model->AddItem(kCopyLink, "링크 주소 복사");
    if (to_phone) model->AddItem(kSendLinkToPhone, "휴대폰으로 링크 보내기");
  }
  if ((type & CM_TYPEFLAG_MEDIA) &&
      params->GetMediaType() == CM_MEDIATYPE_IMAGE) {
    separator();
    model->AddItem(kOpenImageInNewTab, "새 탭에서 이미지 열기");
    model->AddItem(kSaveImage, "이미지 저장");
    model->AddItem(kCopyImage, "이미지 복사");
    model->AddItem(kCopyImageUrl, "이미지 주소 복사");
    if (UserData::instance()->settings().search_engine == "google" &&
        params->GetSourceUrl().ToString().rfind("http", 0) == 0) {
      model->AddItem(kSearchImage, "Google에서 이미지 검색");
    }
  }
  if ((type & CM_TYPEFLAG_MEDIA) &&
      (params->GetMediaType() == CM_MEDIATYPE_VIDEO ||
       params->GetMediaType() == CM_MEDIATYPE_AUDIO)) {
    separator();
    const bool video = params->GetMediaType() == CM_MEDIATYPE_VIDEO;
    const int state = params->GetMediaStateFlags();
    model->AddCheckItem(kLoopMedia, "반복 재생");
    model->SetChecked(kLoopMedia, (state & CM_MEDIAFLAG_LOOP) != 0);
    if (state & CM_MEDIAFLAG_CAN_TOGGLE_CONTROLS) {
      model->AddCheckItem(kShowMediaControls, "재생 도구 표시");
      model->SetChecked(kShowMediaControls,
                        (state & CM_MEDIAFLAG_CONTROLS) != 0);
    }
    if (video && (state & CM_MEDIAFLAG_CAN_PICTURE_IN_PICTURE)) {
      model->AddCheckItem(kPictureInPicture, "작은 창으로 띄우기");
      model->SetChecked(kPictureInPicture,
                        (state & CM_MEDIAFLAG_PICTURE_IN_PICTURE) != 0);
    }
    // What a page puts together itself has no address others could use.
    if (params->GetSourceUrl().ToString().rfind("http", 0) == 0) {
      model->AddSeparator();
      model->AddItem(kOpenMediaInNewTab,
                     video ? "새 탭에서 동영상 열기" : "새 탭에서 오디오 열기");
      if (state & CM_MEDIAFLAG_CAN_SAVE) {
        model->AddItem(kSaveMedia, video ? "동영상 저장" : "오디오 저장");
      }
      model->AddItem(kCopyMediaUrl,
                     video ? "동영상 주소 복사" : "오디오 주소 복사");
    }
  }
  if (type & CM_TYPEFLAG_EDITABLE) {
    separator();
    AddEditItems(params, model);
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
    if (to_phone) model->AddItem(kSendPageToPhone, "휴대폰으로 보내기");
    if (!aside_) {
      model->AddItem(kSavePage, "페이지 저장");
      model->AddItem(kCapturePage, "화면 캡처");
      model->AddItem(kTranslatePage, "페이지 번역");
    }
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
    case kOpenLinkInWindow:
      manager_->requestWindow(link, manager_->isPrivate());
      return true;
    case kOpenLinkPrivately:
      manager_->requestWindow(link, true);
      return true;
    case kCopyLink:
      manager_->requestCopy(link);
      return true;
    case kSendLinkToPhone:
      PhoneLink::instance()->sendPage(link, QString());
      return true;
    case kSendPageToPhone:
      PhoneLink::instance()->sendPage(url_, title_);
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
    case kCopyImage:
      manager_->requestImageCopy(id_, source);
      return true;
    case kCopyImageUrl:
    case kCopyMediaUrl:
      manager_->requestCopy(source);
      return true;
    case kSearchImage: {
      TabOptions front = background;
      front.activate = !agentDriven();
      manager_->openTab(
          "https://lens.google.com/uploadbyurl?url=" +
              QString::fromLatin1(QUrl::toPercentEncoding(source)),
          front);
      return true;
    }
    case kLoopMedia:
      Tell(frame, "pointed", "loop");
      return true;
    case kShowMediaControls:
      Tell(frame, "pointed", "controls");
      return true;
    case kPictureInPicture: {
      // The page may only do this for a user who has just clicked, and by now
      // the click on the video may be too long ago.
      CefRefPtr<CefDictionaryValue> click = CefDictionaryValue::Create();
      click->SetString("expression", "0");
      click->SetBool("userGesture", true);
      browser->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", click);
      Tell(frame, "pointed", "picture");
      return true;
    }
    case kOpenMediaInNewTab:
      manager_->openTab(source, background);
      return true;
    case kSaveMedia:
      browser->GetHost()->StartDownload(params->GetSourceUrl());
      return true;
    case kSavePage:
      manager_->notifyShortcut("savePage");
      return true;
    case kCapturePage:
      manager_->notifyShortcut("capture");
      return true;
    case kTranslatePage:
      manager_->notifyShortcut("translate");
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
  const int delay = AllTabs::instance()->discardDelay();
  if (delay <= 0) {
    discardTimer_.stop();
    return;
  }
  if (attached_ || aside_ || closing_ || !browser_ || active_) {
    return;
  }
  discardTimer_.start(delay);
}

void BrowserTab::onDiscardTimeout() {
  if (active_ || closing_ || attached_ || !browser_) {
    return;
  }
  if (loading_ || !prompts_.isEmpty() || browser_->GetHost()->HasDevTools() ||
      AllTabs::instance()->hasRunningDownloads() ||
      manager_->hasPopupsOf(id_)) {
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
  if (active_ || closing_ || attached_ || !browser_) return;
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
      createBrowser(url_);
    }
    return;
  }
  if (!active) {
    startDiscardTimer();
  }
}

// -------------------------------------------------------------------- sound

namespace {

class DevToolsEvents : public CefDevToolsMessageObserver {
 public:
  explicit DevToolsEvents(
      std::function<void(const QString&, const QJsonObject&)> event)
      : event_(std::move(event)) {}
  void OnDevToolsEvent(CefRefPtr<CefBrowser> browser,
                       const CefString& method,
                       const void* params,
                       size_t params_size) override {
    const QString name = QString::fromStdString(method.ToString());
    if (!name.startsWith("Media.") && !name.startsWith("WebAudio.")) return;
    event_(name, QJsonDocument::fromJson(
                     QByteArray(static_cast<const char*>(params),
                                static_cast<qsizetype>(params_size)))
                     .object());
  }

 private:
  const std::function<void(const QString&, const QJsonObject&)> event_;
  IMPLEMENT_REFCOUNTING(DevToolsEvents);
};

}  // namespace

void BrowserTab::setMuted(bool muted) {
  if (muted_ == muted) return;
  muted_ = muted;
  if (browser_) browser_->GetHost()->SetAudioMuted(muted);
  emit metaChanged();
}

CefRefPtr<CefAudioHandler> BrowserTab::GetAudioHandler() {
  QMetaObject::invokeMethod(this, &BrowserTab::soundStarted,
                            Qt::QueuedConnection);
  return nullptr;
}

void BrowserTab::soundStarted() {
  quiet_checks_ = 0;
  if (audible_ || !browser_) return;
  audible_ = true;
  sound_timer_.start();
  emit metaChanged();
}

bool BrowserTab::stillPlaying() const {
  for (auto it = sound_frames_.begin(); it != sound_frames_.end(); ++it) {
    if (it.value() > 0 && browser_ &&
        browser_->GetFrameByIdentifier(it.key().toStdString())) {
      return true;
    }
  }
  return std::any_of(players_.begin(), players_.end(),
                     [](bool playing) { return playing; });
}

void BrowserTab::checkSound() {
  if (browser_ && stillPlaying()) {
    quiet_checks_ = 0;
    return;
  }
  if (browser_ && !player_watch_ && !attached_) {
    watchPlayers();
    return;
  }
  // Not at the first silence: one song follows another.
  if (++quiet_checks_ < 2) return;
  sound_timer_.stop();
  audible_ = false;
  players_.clear();
  if (player_watch_ && browser_) {
    browser_->GetHost()->ExecuteDevToolsMethod(0, "Media.disable", nullptr);
    browser_->GetHost()->ExecuteDevToolsMethod(0, "WebAudio.disable", nullptr);
  }
  player_watch_ = nullptr;
  emit metaChanged();
}

void BrowserTab::watchPlayers() {
  player_watch_ = browser_->GetHost()->AddDevToolsMessageObserver(
      new DevToolsEvents(
          [this](const QString& method, const QJsonObject& params) {
            onPlayerEvent(method, params);
          }));
  // Both report what is there already first.
  browser_->GetHost()->ExecuteDevToolsMethod(0, "Media.enable", nullptr);
  browser_->GetHost()->ExecuteDevToolsMethod(0, "WebAudio.enable", nullptr);
}

void BrowserTab::onPlayerEvent(const QString& method,
                               const QJsonObject& params) {
  if (method == "Media.playerEventsAdded") {
    const QString id = params["playerId"].toString();
    for (const QJsonValue& entry : params["events"].toArray()) {
      const QString event =
          QJsonDocument::fromJson(entry["value"].toString().toUtf8())
              .object()["event"]
              .toString();
      if (event == "kPlay") {
        players_.insert(id, true);
      } else if (event == "kPause" || event == "kEnded" ||
                 event == "kWebMediaPlayerDestroyed") {
        players_.insert(id, false);
      }
    }
  } else if (method == "WebAudio.contextCreated" ||
             method == "WebAudio.contextChanged") {
    const QJsonObject context = params["context"].toObject();
    players_.insert(context["contextId"].toString(),
                    context["contextState"] == "running");
  } else if (method == "WebAudio.contextWillBeDestroyed") {
    players_.remove(params["contextId"].toString());
  }
}

bool BrowserTab::OnProcessMessageReceived(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    CefProcessId source_process,
    CefRefPtr<CefProcessMessage> message) {
  if (message->GetName().ToString() != kPageMessage) return false;
  CefRefPtr<CefListValue> arguments = message->GetArgumentList();
  const QString kind = QString::fromStdString(arguments->GetString(0).ToString());
  const QString value =
      QString::fromStdString(arguments->GetString(1).ToString());
  if (kind == "media") {
    sound_frames_.insert(
        QString::fromStdString(frame->GetIdentifier().ToString()),
        value.toInt());
  } else if (kind == "lang") {
    if (!frame->IsMain()) return true;
    language_ = value;
    // The user goes on reading in the language they chose.
    if (!translation_.state.isEmpty()) {
      if (value == translation_.from) {
        translate(translation_.from, translation_.to);
      } else {
        translation_ = Translation();
      }
    }
    emit metaChanged();
  } else if (kind == "texts") {
    if (!translation_.state.isEmpty()) {
      emit textsToTranslate(
          QString::fromStdString(frame->GetIdentifier().ToString()), value);
    }
  } else {
    // A frame that was loaded after the rest.
    if (kind == "page" && !frame->IsMain() && !translation_.state.isEmpty()) {
      Tell(frame, "translate", translation_.to);
    }
    onLoginMessage(frame, kind, value,
                   QString::fromStdString(arguments->GetString(2).ToString()));
  }
  return true;
}

void BrowserTab::tellFrames(const QString& kind, const QString& value) {
  if (!browser_) return;
  std::vector<CefString> ids;
  browser_->GetFrameIdentifiers(ids);
  for (const CefString& id : ids) {
    Tell(browser_->GetFrameByIdentifier(id), kind, value);
  }
}

// ------------------------------------------------------------------- logins

void BrowserTab::onLoginMessage(CefRefPtr<CefFrame> frame, const QString& kind,
                                const QString& value,
                                const QString& said_origin) {
  // An agent's logins are not the user's, and nothing is kept about what
  // happens in a private window.
  if (agentDriven() || !browser_) return;
  const QString origin =
      OriginOf(QString::fromStdString(frame->GetURL().ToString()));
  const QString page = OriginOf(
      QString::fromStdString(browser_->GetMainFrame()->GetURL().ToString()));
  // A sandboxed page has the address of its site, but is not part of it.
  if (origin.isEmpty() || origin != said_origin) return;
  if (kind == "page") {
    if (!frame->IsMain() || !trying_login_) return;
    // The next page after a login: the same form again means that it failed.
    if (value.isEmpty()) {
      loginWorked();
    } else if (origin == trying_login_->origin) {
      trying_login_.reset();
    }
    return;
  }
  // A page inside another one may be made to look like part of it.
  if (origin != page || !Vault::accepts(origin)) return;
  if (kind == "form") {
    login_origin_ = origin;
    login_frame_ = QString::fromStdString(frame->GetIdentifier().ToString());
    emit metaChanged();
    // The page keeps Chromium's own list away where ours is going to be.
    const Vault* vault = Vault::instance();
    if (!driven() && (vault->state() == Vault::State::kLocked ||
                      !vault->loginsFor(origin).isEmpty())) {
      Tell(frame, "logins", QString());
    }
    return;
  }
  if (kind == "field") {
    const QJsonObject field = QJsonDocument::fromJson(value.toUtf8()).object();
    if (!field.isEmpty()) {
      login_origin_ = origin;
      login_frame_ =
          QString::fromStdString(frame->GetIdentifier().ToString());
    }
    emit loginField(field);
    return;
  }
  if (manager_->isPrivate() ||
      !UserData::instance()->settings().save_passwords) {
    return;
  }
  if (kind == "user") {
    typed_user_ = value;
    typed_user_origin_ = origin;
  } else if (kind == "login") {
    const QJsonObject login = QJsonDocument::fromJson(value.toUtf8()).object();
    QString user = login["user"].toString().trimmed();
    if (user.isEmpty() && typed_user_origin_ == origin) user = typed_user_;
    trying_login_ = MadeLogin{origin, user, login["password"].toString()};
    forget_login_.start();
  } else if (kind == "login-gone") {
    loginWorked();
  }
}

void BrowserTab::loginWorked() {
  if (!trying_login_) return;
  made_login_ = std::exchange(trying_login_, std::nullopt);
  typed_user_.clear();
  emit loginMade();
}

void BrowserTab::forgetMadeLogin() {
  if (!made_login_) return;
  made_login_->password.fill(QChar(0));
  made_login_.reset();
  emit metaChanged();
}

void BrowserTab::fillLogin(const QString& user, const QString& password) {
  // Whoever drives the page could read what is filled in.
  if (!browser_ || login_origin_.isEmpty() || agent_ || driven_) return;
  CefRefPtr<CefFrame> frame =
      browser_->GetFrameByIdentifier(login_frame_.toStdString());
  // The page may have moved on since the form was seen.
  if (!frame || OriginOf(QString::fromStdString(frame->GetURL().ToString())) !=
                    login_origin_) {
    return;
  }
  // The frame may move on meanwhile, so the origin goes along.
  CefRefPtr<CefProcessMessage> message = CefProcessMessage::Create(kPageMessage);
  CefRefPtr<CefListValue> arguments = message->GetArgumentList();
  arguments->SetString(0, "fill");
  arguments->SetString(1, user.toStdString());
  arguments->SetString(2, password.toStdString());
  arguments->SetString(3, login_origin_.toStdString());
  frame->SendProcessMessage(PID_RENDERER, message);
}

// -------------------------------------------------------------- translation

void BrowserTab::translate(const QString& from, const QString& to) {
  translation_ = {"on", from, to};
  tellFrames("translate", to);
  emit metaChanged();
}

void BrowserTab::showOriginal() {
  translation_ = Translation();
  tellFrames("original", QString());
  emit metaChanged();
}

void BrowserTab::putTranslated(const QString& frame, const QString& json) {
  if (!browser_ || translation_.state.isEmpty()) return;
  Tell(browser_->GetFrameByIdentifier(frame.toStdString()), "translated", json);
}

bool BrowserTab::Release() const {
  // Never deletes: AllTabs frees the object once it is both closed and
  // unreferenced. May run on any thread.
  BrowserTab* self = const_cast<BrowserTab*>(this);
  const bool closing = closing_.load();
  if (ref_count_.fetch_sub(1) == 1 && closing) {
    AllTabs* all = AllTabs::instance();
    QMetaObject::invokeMethod(
        all, [all, self]() { all->reapTab(self); }, Qt::QueuedConnection);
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

void BrowserTab::windowGone() {
  closing_ = true;
  discardTimer_.stop();
  dismissPrompts();
  browser_view_ = nullptr;
  if (!browser_ && !browser_creating_) emit closed();
}

void BrowserTab::destroyView() {
  if (!browser_view_) return;
  DestroyBrowserView(browser_view_);
  browser_view_ = nullptr;
}

void BrowserTab::setDriven() {
  if (std::exchange(driven_, true)) return;
  emit metaChanged();
}

QString BrowserTab::urlAway(int steps) const {
  if (!browser_) return QString();
  CefRefPtr<EntryList> list = new EntryList;
  browser_->GetHost()->GetNavigationEntries(list, false);
  return list->at < 0 ? QString() : list->urls.value(list->at + steps);
}

QJsonArray BrowserTab::entries(int direction) const {
  QJsonArray found;
  if (!browser_) return found;
  CefRefPtr<EntryList> list = new EntryList;
  browser_->GetHost()->GetNavigationEntries(list, false);
  if (list->at < 0) return found;
  for (int steps = direction; found.size() < 15; steps += direction) {
    const int index = list->at + steps;
    if (index < 0 || index >= list->urls.size()) break;
    QJsonObject entry;
    entry["steps"] = steps;
    entry["url"] = list->urls.at(index);
    entry["title"] = list->titles.at(index);
    found.append(entry);
  }
  return found;
}

void BrowserTab::goAway(int steps) {
  if (!browser_ || steps == 0) return;
  // Unlike history.go(), this also works on a page that has crashed.
  AskEngine(browser_, "Page.getNavigationHistory", nullptr,
            [browser = browser_,
             steps](const std::optional<QJsonObject>& history) {
              if (!history) return;
              const QJsonObject entry =
                  history->value("entries")
                      .toArray()
                      .at(history->value("currentIndex").toInt() + steps)
                      .toObject();
              if (entry.isEmpty()) return;
              CefRefPtr<CefDictionaryValue> params =
                  CefDictionaryValue::Create();
              params->SetInt("entryId", entry.value("id").toInt());
              browser->GetHost()->ExecuteDevToolsMethod(
                  0, "Page.navigateToHistoryEntry", params);
            });
}

bool BrowserTab::ofTheUser() const {
  // |url_| is already the next address while the old page is still there.
  return settings_coming_ || url_.startsWith(kSettingsUrl) ||
         (browser_ && browser_->GetMainFrame() &&
          browser_->GetMainFrame()->GetURL().ToString().rfind(kSettingsUrl,
                                                              0) == 0);
}

void BrowserTab::setAttached(bool attached) {
  attached_ = attached;
  if (attached_) {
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
  createBrowser(url_);
}

void BrowserTab::OnAfterCreated(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  browser_ = browser;
  browser_creating_ = false;
  if (!browser_view_) {
    browser_view_ = CefBrowserView::GetForBrowser(browser);
  }
  discarded_ = false;
  if (muted_) browser->GetHost()->SetAudioMuted(true);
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
  return !inFront() || source == FOCUS_SOURCE_NAVIGATION;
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
  DownloadEntry entry;
  entry.is_private = manager_->isPrivate();
  entry.id = AllTabs::downloadId(download_item->GetId(), entry.is_private);
  entry.name = QFileInfo(candidate).fileName();
  entry.path = candidate;
  entry.state = "in_progress";
  AllTabs::instance()->updateDownload(entry, manager_);
  callback->Continue(candidate.toStdString(),
                     UserData::instance()->settings().ask_download &&
                         !agentDriven());
  return true;
}

void BrowserTab::OnDownloadUpdated(CefRefPtr<CefBrowser> browser,
                                   CefRefPtr<CefDownloadItem> download_item,
                                   CefRefPtr<CefDownloadItemCallback> callback) {
  if (!download_item) return;
  QString state = "in_progress";
  if (download_item->IsComplete()) state = "completed";
  else if (download_item->IsCanceled()) state = "canceled";
  else if (download_item->IsInterrupted()) state = "failed";
  AllTabs* all = AllTabs::instance();
  DownloadEntry entry;
  entry.is_private = manager_->isPrivate();
  entry.id = AllTabs::downloadId(download_item->GetId(), entry.is_private);
  entry.path = QString::fromStdString(download_item->GetFullPath().ToString());
  entry.state = state;
  entry.received = download_item->GetReceivedBytes();
  entry.total = download_item->GetTotalBytes();
  entry.paused = download_item->IsPaused();
  entry.url = QString::fromStdString(download_item->GetOriginalUrl().ToString());
  all->setDownloadCallback(entry.id,
                           state == "in_progress" ? callback : nullptr);
  all->updateDownload(entry, manager_);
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
  constexpr uint32_t kHeld = EVENTFLAG_SHIFT_DOWN | EVENTFLAG_CONTROL_DOWN |
                             EVENTFLAG_ALT_DOWN | EVENTFLAG_COMMAND_DOWN;
  return event.type == KEYEVENT_RAWKEYDOWN && !(event.modifiers & kHeld) &&
         manager_->takesKey(id_, event.windows_key_code);
}

bool BrowserTab::OnKeyEvent(CefRefPtr<CefBrowser> browser,
                            const CefKeyEvent& event,
                            CefEventHandle os_event) {
  // Shortcuts are window accelerators (ViewsWindow::OnAccelerator). Escape is
  // only ours when the page did not use it.
  if (event.type != KEYEVENT_RAWKEYDOWN || event.windows_key_code != 27 ||
      !browser_) {
    return false;
  }
  if (loading_) {
    browser_->StopLoad();
  } else if (aside_shown_ && browser_->GetHost()->IsFullscreen()) {
    // In the panel a page only gets as big as the panel.
    browser_->GetHost()->ExitFullscreen(true);
  } else if (aside_shown_) {
    emit escaped();
  } else {
    return false;
  }
  return true;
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
  player_watch_ = nullptr;
  sound_frames_.clear();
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
  // An agent's scripts always run without a gesture. For others it is up to
  // what was set for the site, or for all of them.
  const CefString page = browser->GetMainFrame()->GetURL();
  if (!user_gesture && !agentDriven() &&
      browser->GetHost()->GetRequestContext()->GetContentSetting(
          page, page, CEF_CONTENT_SETTING_TYPE_POPUPS) !=
          CEF_CONTENT_SETTING_VALUE_ALLOW) {
    return true;
  }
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
    const bool activate = inFront() && !agentDriven() && !it->background;
    popups_.erase(it);
    tab->browser_view_ = popup_browser_view;
    manager_->commitPopup(tab, activate);
    return true;
  }
  return false;
}

bool BrowserTab::OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefFrame> frame,
                                CefRefPtr<CefRequest> request,
                                bool user_gesture,
                                bool is_redirect) {
  const QString url = QString::fromStdString(request->GetURL().ToString());
  if (!url.startsWith("thb:", Qt::CaseInsensitive)) {
    if (frame->IsMain()) changeBackground(false);
    return false;
  }
  // Our pages are for tabs to show, and only when the browser itself or the
  // user sends them there: a web site can redirect to any address.
  const QString page = url.section('?', 0, 0).section('#', 0, 0);
  if (!frame->IsMain() || is_redirect ||
      (page != "thb://chrome/newtab.html" && page != kSettingsUrl &&
       page != "thb://chrome/error.html")) {
    return true;
  }
  changeBackground(true);
  if (page != kSettingsUrl) return false;
  if (!agent_ && !driven_) {
    settings_coming_ = true;
    return false;
  }
  // What drove this tab may still have a script in it. A new one is clean.
  url_ = QString::fromStdString(frame->GetURL().ToString());
  const bool for_user = !agentDriven();
  QTimer::singleShot(0, this, [this, url, for_user]() {
    emit metaChanged();
    if (for_user && !closing_) manager_->createTab(url);
  });
  return true;
}

bool BrowserTab::OnOpenURLFromTab(CefRefPtr<CefBrowser> browser,
                                  CefRefPtr<CefFrame> frame,
                                  const CefString& target_url,
                                  cef_window_open_disposition_t target_disposition,
                                  bool user_gesture) {
  if (target_disposition == CEF_WOD_CURRENT_TAB) return false;
  if (target_disposition == CEF_WOD_NEW_WINDOW && !agentDriven()) {
    manager_->requestWindow(QString::fromStdString(target_url.ToString()),
                            manager_->isPrivate());
    return true;
  }
  TabOptions options;
  options.activate = inFront() && !agentDriven() &&
                     target_disposition != CEF_WOD_NEW_BACKGROUND_TAB;
  options.agent = agentDriven();
  options.aside = aside_;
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
  AllTabs* all = AllTabs::instance();
  QMetaObject::invokeMethod(
      all,
      [all, tab_id, prompt]() {
        if (BrowserTab* tab = all->tabById(tab_id)) {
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
  AllTabs* all = AllTabs::instance();
  // Navigating from inside this callback would race the process teardown.
  QMetaObject::invokeMethod(
      all,
      [all, tab_id, failed]() {
        if (BrowserTab* tab = all->tabById(tab_id)) {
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
  // Unlike for other permissions, answers are not remembered by themselves.
  CefRefPtr<CefRequestContext> context = browser->GetHost()->GetRequestContext();
  std::vector<cef_content_setting_types_t> kinds;
  if (requested_permissions & CEF_MEDIA_PERMISSION_DEVICE_VIDEO_CAPTURE) {
    kinds.push_back(CEF_CONTENT_SETTING_TYPE_MEDIASTREAM_CAMERA);
  }
  if (requested_permissions & CEF_MEDIA_PERMISSION_DEVICE_AUDIO_CAPTURE) {
    kinds.push_back(CEF_CONTENT_SETTING_TYPE_MEDIASTREAM_MIC);
  }
  const bool screen =
      requested_permissions & (CEF_MEDIA_PERMISSION_DESKTOP_VIDEO_CAPTURE |
                               CEF_MEDIA_PERMISSION_DESKTOP_AUDIO_CAPTURE);
  size_t allowed = 0;
  for (cef_content_setting_types_t kind : kinds) {
    const cef_content_setting_values_t value =
        context->GetContentSetting(requesting_origin, requesting_origin, kind);
    if (value == CEF_CONTENT_SETTING_VALUE_BLOCK) {
      callback->Cancel();
      return true;
    }
    if (value == CEF_CONTENT_SETTING_VALUE_ALLOW) ++allowed;
  }
  if (!screen && !kinds.empty() && allowed == kinds.size()) {
    callback->Continue(requested_permissions);
    return true;
  }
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
  prompt.dismiss = [callback]() { callback->Cancel(); };
  prompt.reply = [callback, requested_permissions, requesting_origin, context,
                  kinds](bool ok, const QString&, const QString&) {
    for (cef_content_setting_types_t kind : kinds) {
      context->SetContentSetting(requesting_origin, requesting_origin, kind,
                                 ok ? CEF_CONTENT_SETTING_VALUE_ALLOW
                                    : CEF_CONTENT_SETTING_VALUE_BLOCK);
    }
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
  // Leaving the page is not an answer to remember.
  prompt.dismiss = [callback]() {
    callback->Continue(CEF_PERMISSION_RESULT_DISMISS);
  };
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

void BrowserTab::dismissPrompt(int promptId) {
  for (int i = 0; i < prompts_.size(); ++i) {
    if (prompts_.at(i).id != promptId) continue;
    const TabPrompt prompt = prompts_.takeAt(i);
    if (prompt.dismiss) {
      prompt.dismiss();
    } else {
      prompt.reply(false, QString(), QString());
    }
    emit promptsChanged();
    return;
  }
}

void BrowserTab::dismissPrompts() {
  while (!prompts_.isEmpty()) dismissPrompt(prompts_.first().id);
}

void BrowserTab::OnLoadingStateChange(CefRefPtr<CefBrowser> browser,
                                      bool isLoading,
                                      bool canGoBack,
                                      bool canGoForward) {
  // Fires as soon as a navigation starts, before the server answers.
  loading_ = isLoading;
  // A file that was fetched, or a page that was stopped on the way: what is
  // on the screen is still the page from before.
  // This may also be the end of the page before the one just asked for.
  if (isLoading) {
    asked_ = false;
  } else if (!asked_ && !arrived_url_.isEmpty()) {
    url_ = arrived_url_;
  }
  emit metaChanged();
}

// A page that was left can still report that it has loaded, after the next one
// is on the screen. Taking its address then would name the wrong page.
bool BrowserTab::isShownPage(CefRefPtr<CefFrame> frame) const {
  if (!frame || !frame->IsMain() || !browser_) return false;
  CefRefPtr<CefFrame> main = browser_->GetMainFrame();
  return main && main->GetIdentifier() == frame->GetIdentifier();
}

void BrowserTab::OnLoadStart(CefRefPtr<CefBrowser> browser,
                             CefRefPtr<CefFrame> frame,
                             TransitionType transition_type) {
  if (isShownPage(frame)) {
    url_ = arrived_url_ = frame->GetURL().ToString().c_str();
    sound_frames_.clear();
    players_.clear();
    login_origin_.clear();
    language_.clear();
    emit metaChanged();
  }
  if (frame && !manager_->isPrivate()) {
    UserData::instance()->noteOrigin(
        OriginOf(QString::fromStdString(frame->GetURL().ToString())));
  }
}

void BrowserTab::OnLoadEnd(CefRefPtr<CefBrowser> browser,
                           CefRefPtr<CefFrame> frame,
                           int httpStatusCode) {
  if (isShownPage(frame)) {
    url_ = arrived_url_ = frame->GetURL().ToString().c_str();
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
  settings_coming_ = false;
  const QString next = QString::fromStdString(url.ToString());
  changeBackground(next.startsWith("thb:"));  // back to a page kept as it was
  arrived_url_ = next;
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
    IconCallback(int tab_id, int request) : tab_id_(tab_id), request_(request) {}
    void OnDownloadImageFinished(const CefString& image_url,
                                 int http_status_code,
                                 CefRefPtr<CefImage> image) override {
      BrowserTab* tab = AllTabs::instance()->tabById(tab_id_);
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
      // The shortcuts of the new tab page show the same icon.
      if (!data.isEmpty() && !tab->manager_->isPrivate()) {
        UserData::instance()->noteFavicon(tab->url_, data);
      }
    }

   private:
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
        url, true, 32, false, new IconCallback(id_, favicon_request_));
    return;
  }
  if (!favicon_url_.isEmpty()) {
    favicon_url_.clear();
    emit metaChanged();
  }
}
