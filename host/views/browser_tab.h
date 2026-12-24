#pragma once

#include <QObject>
#include <QString>
#include <QTimer>
#include <QUuid>
#include <atomic>

#include "include/cef_browser.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_browser_view_delegate.h"
#include "include/cef_client.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_display_handler.h"
#include "include/cef_focus_handler.h"
#include "include/cef_keyboard_handler.h"
#include "include/cef_download_handler.h"
#include "include/cef_find_handler.h"
#include "include/cef_print_handler.h"
#include "include/cef_life_span_handler.h"
#include "include/cef_load_handler.h"

class BrowserTabs;

// One browser tab rendered by a CEF Views CefBrowserView (native child view
// inside the CefWindow, GPU compositing path). No Qt GUI dependency.
class BrowserTab : public QObject,
                   public CefClient,
                   public CefLifeSpanHandler,
                   public CefLoadHandler,
                   public CefDisplayHandler,
                   public CefFocusHandler,
                   public CefKeyboardHandler,
                   public CefDownloadHandler,
                   public CefFindHandler,
                   public CefPrintHandler,
                   public CefDevToolsMessageObserver,
                   public CefBrowserViewDelegate {
  Q_OBJECT

 public:
  BrowserTab(int id, BrowserTabs* manager);
  ~BrowserTab() override;

  int id() const { return id_; }
  QString targetId() const { return target_id_; }
  QString title() const { return title_; }
  QString url() const { return url_; }
  QString faviconUrl() const { return favicon_url_; }
  bool loading() const { return loading_; }
  bool discarded() const { return discarded_; }
  bool hasBrowser() const { return browser_ != nullptr; }
  bool isActive() const { return active_; }
  int groupId() const { return group_id_; }
  void setGroupId(int id) { group_id_ = id; }
  CefRefPtr<CefBrowser> browser() const { return browser_; }
  CefRefPtr<CefBrowserView> browserView() const { return browser_view_; }

  void createBrowser(CefWindowHandle parent,
                     int width,
                     int height,
                     const QString& url);
  void loadUrl(const QString& url);
  void setActive(bool active);
  void resizeView(int width, int height) {}
  void closeForGood();
  void setPinned(bool pinned);
  void ensureBrowser();

  // CefClient
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefFocusHandler> GetFocusHandler() override { return this; }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }
  CefRefPtr<CefFindHandler> GetFindHandler() override { return this; }
  CefRefPtr<CefPrintHandler> GetPrintHandler() override { return this; }

  // CefLifeSpanHandler
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;
  bool OnBeforePopup(CefRefPtr<CefBrowser> browser,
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
                     bool* no_javascript_access) override;

  // CefLoadHandler
  void OnLoadStart(CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefFrame> frame,
                   TransitionType transition_type) override;
  void OnLoadEnd(CefRefPtr<CefBrowser> browser,
                 CefRefPtr<CefFrame> frame,
                 int httpStatusCode) override;

  // CefFocusHandler
  void OnGotFocus(CefRefPtr<CefBrowser> browser) override;

  // CefKeyboardHandler
  bool OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                     const CefKeyEvent& event,
                     CefEventHandle os_event,
                     bool* is_keyboard_shortcut) override;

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
  void OnTitleChange(CefRefPtr<CefBrowser> browser,
                     const CefString& title) override;
  void OnFaviconURLChange(
      CefRefPtr<CefBrowser> browser,
      const std::vector<CefString>& icon_urls) override;

  // CefDevToolsMessageObserver
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser,
                              int message_id,
                              bool success,
                              const void* result,
                              size_t result_size) override;
  void OnDevToolsEvent(CefRefPtr<CefBrowser> browser,
                       const CefString& method,
                       const void* params,
                       size_t params_size) override;

  // CefBrowserViewDelegate
  cef_runtime_style_t GetBrowserRuntimeStyle() override {
    return CEF_RUNTIME_STYLE_ALLOY;
  }

 signals:
  void metaChanged();
  void focusGained();
  void findResult(int count, int ordinal, bool finalUpdate);
  void closed();
  void browserReady();
  void willDiscard();
  void devToolsMethodResult(int messageId, bool success, const QByteArray& result);
  void devToolsEvent(const QString& method, const QByteArray& params);

 private:
  void onDiscardTimeout();
  void startDiscardTimer();

  int id_;
  QString target_id_;
  BrowserTabs* manager_;
  CefRefPtr<CefBrowser> browser_;
  CefRefPtr<CefBrowserView> browser_view_;
  CefRefPtr<CefRegistration> devtools_registration_;
  int viewWidth_ = 1024;
  int viewHeight_ = 700;
  CefWindowHandle parentHandle_ = 0;
  QString title_;
  QString url_;
  QString favicon_url_;
  QString pendingUrl_;
  bool loading_ = false;
  bool active_ = false;
  bool closing_ = false;
  bool browser_creating_ = false;
  bool discardRequested_ = false;
  bool discarded_ = false;
  bool pinned_ = false;
  int group_id_ = 0;
  int discardDelayMs_ = 60000;
  QTimer discardTimer_;

  // Manual refcounting: QObject (the tab manager) owns this object's lifetime.
  void AddRef() const override { ref_count_.fetch_add(1); }
  bool Release() const override {
    ref_count_.fetch_sub(1);
    return false;
  }
  bool HasOneRef() const override { return ref_count_.load() == 1; }
  bool HasAtLeastOneRef() const override { return ref_count_.load() >= 1; }

  mutable std::atomic<int> ref_count_{0};
  DISALLOW_COPY_AND_ASSIGN(BrowserTab);
};
