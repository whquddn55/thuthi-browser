#pragma once

#include <atomic>
#include <QImage>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUuid>

#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_display_handler.h"
#include "include/cef_life_span_handler.h"
#include "include/cef_load_handler.h"
#include "include/cef_render_handler.h"

class BrowserTabs;

// One browser tab: owns a CefBrowser rendered off-screen and keeps the last
// painted frame plus tab metadata. Background tabs are hidden and, after a
// delay, discarded (browser closed; recreated on activation).
class BrowserTab : public QObject,
                   public CefClient,
                   public CefRenderHandler,
                   public CefLifeSpanHandler,
                   public CefLoadHandler,
                   public CefDisplayHandler,
                   public CefDevToolsMessageObserver {
  Q_OBJECT

 public:
  BrowserTab(int id, BrowserTabs* manager);
  ~BrowserTab() override;

  int id() const { return id_; }
  QString targetId() const { return target_id_; }
  QString title() const { return title_; }
  QString url() const { return url_; }
  bool loading() const { return loading_; }
  bool discarded() const { return discarded_; }
  bool hasBrowser() const { return browser_ != nullptr; }
  bool isActive() const { return active_; }
  const QImage& image() const { return image_; }
  CefRefPtr<CefBrowser> browser() const { return browser_; }

  void createBrowser(CefWindowHandle parent,
                     int width,
                     int height,
                     const QString& url);
  void loadUrl(const QString& url);
  void setActive(bool active);
  void resizeView(int width, int height);
  void closeForGood();
  void setPinned(bool pinned);
  void ensureBrowser();

  // CefClient
  CefRefPtr<CefRenderHandler> GetRenderHandler() override { return this; }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }

  // CefRenderHandler
  void GetViewRect(CefRefPtr<CefBrowser> browser, CefRect& rect) override;
  bool GetScreenInfo(CefRefPtr<CefBrowser> browser,
                     CefScreenInfo& screen_info) override;
  void OnPaint(CefRefPtr<CefBrowser> browser,
               PaintElementType type,
               const RectList& dirtyRects,
               const void* buffer,
               int width,
               int height) override;
  void OnPopupShow(CefRefPtr<CefBrowser> browser, bool show) override;
  void OnPopupSize(CefRefPtr<CefBrowser> browser, const CefRect& rect) override;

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

  // CefDisplayHandler
  void OnTitleChange(CefRefPtr<CefBrowser> browser,
                     const CefString& title) override;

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

 signals:
  void frameUpdated();
  void metaChanged();
  void closed();
  void browserReady();
  void devToolsMethodResult(int messageId, bool success, const QByteArray& result);
  void devToolsEvent(const QString& method, const QByteArray& params);

 private:
  void onDiscardTimeout();
  void startDiscardTimer();

  int id_;
  QString target_id_;
  BrowserTabs* manager_;
  CefRefPtr<CefBrowser> browser_;
  CefRefPtr<CefRegistration> devtools_registration_;
  QImage image_;
  QImage popupImage_;
  CefRect popupRect_;
  bool popupVisible_ = false;
  int viewWidth_ = 1024;
  int viewHeight_ = 700;
  CefWindowHandle parentHandle_ = 0;
  QString title_;
  QString url_;
  QString pendingUrl_;
  bool loading_ = false;
  bool active_ = false;
  bool closing_ = false;
  bool browser_creating_ = false;
  bool discardRequested_ = false;
  bool discarded_ = false;
  bool pinned_ = false;
  int discardDelayMs_ = 60000;
  QTimer discardTimer_;

  // Manual refcounting: QObject (the tab manager) owns this object's
  // lifetime, so Release() must never `delete this` (CEF's
  // IMPLEMENT_REFCOUNTING does, which leaves the manager with a dangling
  // pointer after a browser closes).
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
