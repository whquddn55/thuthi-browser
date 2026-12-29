#pragma once

#include <QObject>
#include <QString>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QStringList>
#include <QTimer>
#include <QUuid>
#include <atomic>
#include <functional>
#include <optional>
#include <utility>

#include "include/cef_browser.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_browser_view_delegate.h"
#include "include/cef_client.h"
#include "include/cef_context_menu_handler.h"
#include "include/cef_display_handler.h"
#include "include/cef_focus_handler.h"
#include "include/cef_keyboard_handler.h"
#include "include/cef_download_handler.h"
#include "include/cef_find_handler.h"
#include "include/cef_print_handler.h"
#include "include/cef_life_span_handler.h"
#include "include/cef_load_handler.h"
#include "include/cef_permission_handler.h"
#include "include/cef_request_handler.h"

class BrowserTabs;

// A question a page is waiting on: a permission or an HTTP login.
struct TabPrompt {
  int id = 0;
  QString kind;  // permission | auth
  QString origin;
  QStringList items;  // permission names, or the auth realm
  quint64 cef_id = 0;
  std::function<void(bool ok, const QString& user, const QString& password)>
      reply;
  std::function<void()> dismiss;  // the page went away; else like a no
};

// A login the user just went through, which they may want to keep.
struct MadeLogin {
  QString origin;
  QString user;
  QString password;
};

// Where a page is with being translated.
struct Translation {
  QString state;  // "" | on (what the page shows, and what it still loads)
  QString from;
  QString to;
};

// Takes |view| out of its window and ends its page, shortly after the call.
void DestroyBrowserView(CefRefPtr<CefBrowserView> view);

// One browser tab rendered by a CEF Views CefBrowserView (native child view
// inside the CefWindow, GPU compositing path). No Qt GUI dependency.
class BrowserTab : public QObject,
                   public CefClient,
                   public CefLifeSpanHandler,
                   public CefLoadHandler,
                   public CefDisplayHandler,
                   public CefDragHandler,
                   public CefFocusHandler,
                   public CefKeyboardHandler,
                   public CefDownloadHandler,
                   public CefFindHandler,
                   public CefPrintHandler,
                   public CefRequestHandler,
                   public CefContextMenuHandler,
                   public CefPermissionHandler,
                   public CefBrowserViewDelegate {
  Q_OBJECT

 public:
  BrowserTab(int id, BrowserTabs* manager);
  ~BrowserTab() override;

  int id() const { return id_; }
  QString targetId() const { return target_id_; }
  QString title() const { return title_; }
  QString url() const { return url_; }
  QString faviconUrl() const { return favicon_url_; }        // data: URL
  QString faviconSource() const { return favicon_source_; }  // where it came from
  bool loading() const { return loading_; }
  bool discarded() const { return discarded_; }
  bool hasBrowser() const { return browser_ != nullptr; }
  bool isActive() const { return active_; }
  int groupId() const { return group_id_; }
  void setGroupId(int id) { group_id_ = id; }
  // Agent tabs are opened over CDP. They keep rendering behind the active tab
  // so that input and screenshots work, and never take focus on their own.
  bool isAgent() const { return agent_; }
  void setAgent(bool agent) { agent_ = agent; }
  // Shown in the panel of the agents instead of the tab strip: their tabs, and
  // what the user opens from one of those pages.
  bool isAside() const { return aside_; }
  void setAside(bool aside) { aside_ = aside; }
  // Whether that panel is open and shows this tab.
  void setAsideShown(bool shown) { aside_shown_ = shown; }
  // The user is looking at the page.
  bool inFront() const { return active_ || aside_shown_; }
  // The user took the tab over from its agent, for now or for good.
  void setUserInControl(bool value) { user_in_control_ = value; }
  // Questions of the page go to the agent, and what it opens stays behind.
  bool agentDriven() const { return agent_ && !user_in_control_; }
  // Whether another program ever gave this tab a command over CDP. That lasts:
  // it may have left scripts behind for every page the tab will show.
  bool driven() const { return driven_; }
  void setDriven();
  // Whether the tab shows the settings, or is about to. CDP is refused there,
  // and a tab that was driven never gets there.
  bool ofTheUser() const;
  // The window the tab is in, which it may change.
  BrowserTabs* manager() const { return manager_; }
  void setManager(BrowserTabs* manager);
  // True the first time it is asked about the page now shown.
  bool noteVisit() { return std::exchange(visited_url_, url_) != url_; }
  // Whether the page at url() is the one on the screen, not one on its way.
  bool arrived() const { return url_ == arrived_url_; }
  void setInitialUrl(const QString& url) { url_ = url; }
  // Shows a saved tab without loading it until it is activated.
  void setRestored(const QString& url, const QString& title,
                   const QString& favicon);
  void toggleDevTools();
  int openerId() const { return opener_id_; }
  void setOpenerId(int id) { opener_id_ = id; }
  const QList<TabPrompt>& prompts() const { return prompts_; }
  void answerPrompt(int promptId, bool ok, const QString& user = QString(),
                    const QString& password = QString());
  // The question goes away without an answer that would be remembered.
  void dismissPrompt(int promptId);
  CefRefPtr<CefBrowser> browser() const { return browser_; }
  CefRefPtr<CefBrowserView> browserView() const { return browser_view_; }
  // The page that many steps back (negative) or forward, if there is one.
  QString urlAway(int steps) const;
  // Those pages in one direction, -1 or 1, the nearest first:
  // [{steps, url, title}].
  QJsonArray entries(int direction) const;
  void goAway(int steps);

  void createBrowser(const QString& url);
  // What is behind a page that says nothing about it. Web pages expect white,
  // pages of ours must not flash.
  void changeBackground(bool ours);
  void loadUrl(const QString& url);
  void setActive(bool active);
  void closeForGood();
  // The window went away together with the page's view.
  void windowGone();
  bool referenced() const { return ref_count_.load() > 0; }
  // Pinned to the front of the tab strip.
  bool pinned() const { return pinned_; }
  void setPinned(bool pinned) { pinned_ = pinned; }
  // Something in the page can be heard, or could be if it were not muted.
  bool audible() const { return audible_; }
  bool muted() const { return muted_; }
  void setMuted(bool muted);
  // The site of the login form the page shows, if passwords are kept for it.
  const QString& loginOrigin() const { return login_origin_; }
  void fillLogin(const QString& user, const QString& password);
  // Kept for a few minutes, or until it is taken care of.
  const std::optional<MadeLogin>& madeLogin() const { return made_login_; }
  void forgetMadeLogin();
  // The language of the page, "ko" for one, or empty.
  const QString& language() const { return language_; }
  const Translation& translation() const { return translation_; }
  void translate(const QString& from, const QString& to);
  void showOriginal();
  // The answer to textsToTranslate().
  void putTranslated(const QString& frame, const QString& json);
  // While a CDP client is attached the page has to stay loaded.
  void setAttached(bool attached);
  bool attached() const { return attached_; }
  // Frees the page after it was out of sight for AllTabs::discardDelay().
  void startDiscardTimer();
  void ensureBrowser();

  // CefClient
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefDragHandler> GetDragHandler() override { return this; }
  CefRefPtr<CefFocusHandler> GetFocusHandler() override { return this; }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }
  CefRefPtr<CefFindHandler> GetFindHandler() override { return this; }
  CefRefPtr<CefPrintHandler> GetPrintHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override {
    return this;
  }
  CefRefPtr<CefPermissionHandler> GetPermissionHandler() override {
    return this;
  }
  // Asked for whenever the page starts to be heard. It is the only sign of that
  // there is; a handler of ours would have to play the sound itself.
  CefRefPtr<CefAudioHandler> GetAudioHandler() override;
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefFrame> frame,
                                CefProcessId source_process,
                                CefRefPtr<CefProcessMessage> message) override;

  // CefLifeSpanHandler
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;
  bool OnBeforePopup(CefRefPtr<CefBrowser> browser,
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
                     bool* no_javascript_access) override;
  bool DoClose(CefRefPtr<CefBrowser> browser) override;
  void OnBeforePopupAborted(CefRefPtr<CefBrowser> browser,
                            int popup_id) override;

  // CefContextMenuHandler
  void OnBeforeContextMenu(CefRefPtr<CefBrowser> browser,
                           CefRefPtr<CefFrame> frame,
                           CefRefPtr<CefContextMenuParams> params,
                           CefRefPtr<CefMenuModel> model) override;
  bool OnContextMenuCommand(CefRefPtr<CefBrowser> browser,
                            CefRefPtr<CefFrame> frame,
                            CefRefPtr<CefContextMenuParams> params,
                            int command_id,
                            EventFlags event_flags) override;

  // CefRequestHandler
  bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                      CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefRequest> request,
                      bool user_gesture,
                      bool is_redirect) override;
  bool OnOpenURLFromTab(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefFrame> frame,
                        const CefString& target_url,
                        cef_window_open_disposition_t target_disposition,
                        bool user_gesture) override;
  bool GetAuthCredentials(CefRefPtr<CefBrowser> browser,
                          const CefString& origin_url,
                          bool isProxy,
                          const CefString& host,
                          int port,
                          const CefString& realm,
                          const CefString& scheme,
                          CefRefPtr<CefAuthCallback> callback) override;
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                 TerminationStatus status,
                                 int error_code,
                                 const CefString& error_string) override;

  // CefPermissionHandler
  bool OnRequestMediaAccessPermission(
      CefRefPtr<CefBrowser> browser,
      CefRefPtr<CefFrame> frame,
      const CefString& requesting_origin,
      uint32_t requested_permissions,
      CefRefPtr<CefMediaAccessCallback> callback) override;
  bool OnShowPermissionPrompt(
      CefRefPtr<CefBrowser> browser,
      uint64_t prompt_id,
      const CefString& requesting_origin,
      uint32_t requested_permissions,
      CefRefPtr<CefPermissionPromptCallback> callback) override;
  void OnDismissPermissionPrompt(
      CefRefPtr<CefBrowser> browser,
      uint64_t prompt_id,
      cef_permission_request_result_t result) override;

  // CefLoadHandler
  void OnLoadingStateChange(CefRefPtr<CefBrowser> browser,
                            bool isLoading,
                            bool canGoBack,
                            bool canGoForward) override;
  void OnLoadStart(CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefFrame> frame,
                   TransitionType transition_type) override;
  void OnLoadEnd(CefRefPtr<CefBrowser> browser,
                 CefRefPtr<CefFrame> frame,
                 int httpStatusCode) override;

  // CefDragHandler
  bool OnDragEnter(CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefDragData> data,
                   DragOperationsMask mask) override {
    emit somethingDragged();
    return false;
  }

  // CefFocusHandler
  void OnGotFocus(CefRefPtr<CefBrowser> browser) override;
  bool OnSetFocus(CefRefPtr<CefBrowser> browser, FocusSource source) override;

  // CefKeyboardHandler
  bool OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                     const CefKeyEvent& event,
                     CefEventHandle os_event,
                     bool* is_keyboard_shortcut) override;
  bool OnKeyEvent(CefRefPtr<CefBrowser> browser,
                  const CefKeyEvent& event,
                  CefEventHandle os_event) override;

  // CefDownloadHandler
  bool OnBeforeDownload(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefDownloadItem> download_item,
                        const CefString& suggested_name,
                        CefRefPtr<CefBeforeDownloadCallback> callback) override;
  void OnDownloadUpdated(CefRefPtr<CefBrowser> browser,
                         CefRefPtr<CefDownloadItem> download_item,
                         CefRefPtr<CefDownloadItemCallback> callback) override;

  // CefFindHandler
  void OnFindResult(CefRefPtr<CefBrowser> browser,
                    int identifier,
                    int count,
                    const CefRect& selectionRect,
                    int activeMatchOrdinal,
                    bool finalUpdate) override;

  // CefPrintHandler
  void OnPrintStart(CefRefPtr<CefBrowser> browser) override;
  void OnPrintSettings(CefRefPtr<CefBrowser> browser,
                       CefRefPtr<CefPrintSettings> settings,
                       bool get_defaults) override;
  bool OnPrintDialog(CefRefPtr<CefBrowser> browser,
                     bool has_selection,
                     CefRefPtr<CefPrintDialogCallback> callback) override;
  bool OnPrintJob(CefRefPtr<CefBrowser> browser,
                  const CefString& document_name,
                  const CefString& pdf_file_path,
                  CefRefPtr<CefPrintJobCallback> callback) override;
  void OnPrintReset(CefRefPtr<CefBrowser> browser) override;
  CefSize GetPdfPaperSize(CefRefPtr<CefBrowser> browser,
                          int device_units_per_inch) override;

  // CefDisplayHandler
  void OnAddressChange(CefRefPtr<CefBrowser> browser,
                       CefRefPtr<CefFrame> frame,
                       const CefString& url) override;
  void OnFullscreenModeChange(CefRefPtr<CefBrowser> browser,
                              bool fullscreen) override;
  void OnTitleChange(CefRefPtr<CefBrowser> browser,
                     const CefString& title) override;
  void OnFaviconURLChange(
      CefRefPtr<CefBrowser> browser,
      const std::vector<CefString>& icon_urls) override;
  void OnStatusMessage(CefRefPtr<CefBrowser> browser,
                       const CefString& value) override {
    emit linkPointed(QString::fromStdString(value.ToString()));
  }


  // CefBrowserViewDelegate
  void OnLayoutChanged(CefRefPtr<CefView> view,
                       const CefRect& new_bounds) override {
    if (new_bounds.width != view_size_.width ||
        new_bounds.height != view_size_.height) {
      view_size_ = CefSize(new_bounds.width, new_bounds.height);
      emit viewResized();
    }
  }
  cef_runtime_style_t GetBrowserRuntimeStyle() override {
    return CEF_RUNTIME_STYLE_ALLOY;
  }
  CefRefPtr<CefBrowserViewDelegate> GetDelegateForPopupBrowserView(
      CefRefPtr<CefBrowserView> browser_view,
      const CefBrowserSettings& settings,
      CefRefPtr<CefClient> client,
      bool is_devtools) override;
  bool OnPopupBrowserViewCreated(CefRefPtr<CefBrowserView> browser_view,
                                 CefRefPtr<CefBrowserView> popup_browser_view,
                                 bool is_devtools) override;

 signals:
  void metaChanged();
  void focusGained();
  void escaped();  // the page had no use for the Escape key
  void focusLost();  // its process ended and a new one took over
  void findResult(int count, int ordinal, bool finalUpdate);
  void closed();
  void browserReady();
  void viewResized();
  void willDiscard();
  void promptsChanged();
  void fullscreenRequested(bool fullscreen);
  // The user is in a field of a login: {typed, x, y, w, h}, in pixels of the
  // screen from the corner of the page. Empty once they are not.
  void loginField(const QJsonObject& field);
  void loginMade();
  // The pointer is on a link to |url|, or on none any more.
  void linkPointed(const QString& url);
  void somethingDragged();
  // |json|: {id, texts}
  void textsToTranslate(const QString& frame, const QString& json);

 private:
  bool isShownPage(CefRefPtr<CefFrame> frame) const;
  CefSize view_size_;
  struct PendingPopup {
    BrowserTab* tab = nullptr;
    bool background = false;
  };

  void addPrompt(TabPrompt prompt);
  void dismissPrompts();
  void onDiscardTimeout();
  void onLoginMessage(CefRefPtr<CefFrame> frame, const QString& kind,
                      const QString& value,
                      const QString& said_origin);
  void loginWorked();
  void tellFrames(const QString& kind, const QString& value);
  void soundStarted();
  void checkSound();
  void watchPlayers();
  void onPlayerEvent(const QString& method, const QJsonObject& params);
  bool stillPlaying() const;

  int id_;
  QString target_id_;
  BrowserTabs* manager_;
  CefRefPtr<CefBrowser> browser_;
  CefRefPtr<CefBrowserView> browser_view_;
  QString title_;
  QString url_;
  QString arrived_url_;
  bool asked_ = false;  // for a page, which has not begun to load
  QString visited_url_;
  QString favicon_url_;  // data: URL
  QString favicon_source_;
  int favicon_request_ = 0;
  QString pendingUrl_;
  bool loading_ = false;
  bool active_ = false;
  bool refocus_ = false;
  std::atomic<bool> closing_{false};
  bool behind_ours_ = false;
  bool browser_creating_ = false;
  bool discardRequested_ = false;
  bool discarded_ = false;
  bool pinned_ = false;
  bool attached_ = false;
  bool driven_ = false;
  bool settings_coming_ = false;  // allowed, but not there yet
  QString login_origin_;
  QString login_frame_;
  QString typed_user_;  // on the first page of a login in two steps
  QString typed_user_origin_;
  std::optional<MadeLogin> trying_login_;  // not known yet whether it worked
  std::optional<MadeLogin> made_login_;
  QTimer forget_login_;
  QString language_;
  Translation translation_;
  bool audible_ = false;
  bool muted_ = false;
  int quiet_checks_ = 0;
  QTimer sound_timer_;                // runs while the tab is audible
  QHash<QString, int> sound_frames_;  // elements playing, by frame
  // For sound that page.js cannot see: players outside the document, and Web
  // Audio. Watched over DevTools for as long as it lasts.
  CefRefPtr<CefRegistration> player_watch_;
  QHash<QString, bool> players_;
  bool aside_ = false;
  bool aside_shown_ = false;
  std::atomic<bool> agent_{false};  // these two are read on the IO thread too
  std::atomic<bool> user_in_control_{false};
  int group_id_ = 0;
  int opener_id_ = 0;
  int next_prompt_id_ = 1;
  QList<TabPrompt> prompts_;
  QHash<int, PendingPopup> popups_;  // CEF popup id -> tab being created
  CefRefPtr<CefRegistration> busy_check_;
  int busy_check_id_ = 0;
  QTimer discardTimer_;

  // Manual refcounting: QObject (the window's tabs) owns this object's lifetime.
  void AddRef() const override { ref_count_.fetch_add(1); }
  bool Release() const override;
  bool HasOneRef() const override { return ref_count_.load() == 1; }
  bool HasAtLeastOneRef() const override { return ref_count_.load() >= 1; }

  void discard();
  void destroyView();

  mutable std::atomic<int> ref_count_{0};
  DISALLOW_COPY_AND_ASSIGN(BrowserTab);
};
