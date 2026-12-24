#pragma once

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QStringList>
#include <atomic>

#include "chrome_ui.h"
#include "include/cef_browser.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_overlay_controller.h"
#include "include/views/cef_panel.h"
#include "include/views/cef_window.h"
#include "include/views/cef_window_delegate.h"

// Native CEF Views window: its chrome (tab strip, toolbar, vertical tabs) is
// HTML/CSS rendered in CefBrowserViews (thb://chrome), so it can match Edge's
// rounded, light UI. Each content tab is a CefBrowserView in |content_|.
class ViewsWindow : public QObject, public CefWindowDelegate {
  Q_OBJECT

 public:
  explicit ViewsWindow(QObject* parent = nullptr);
  ~ViewsWindow() override;

  void Create(const QStringList& initialUrls);

  // CefWindowDelegate
  void OnWindowCreated(CefRefPtr<CefWindow> window) override;
  void OnWindowDestroyed(CefRefPtr<CefWindow> window) override;
  bool CanClose(CefRefPtr<CefWindow> window) override { return true; }
  cef_runtime_style_t GetWindowRuntimeStyle() override {
    return CEF_RUNTIME_STYLE_ALLOY;
  }
  CefRect GetInitialBounds(CefRefPtr<CefWindow> window) override {
    return CefRect(0, 0, 1200, 800);
  }

 private:
  struct FavoriteItem {
    QString title;
    QString url;
    QString favicon;
  };
  struct HistoryItem {
    QString title;
    QString url;
    qint64 time = 0;
  };
  struct WorkspaceItem {
    int id = 0;
    QString name;
    QStringList urls;
  };

  void buildUi();
  void loadUiState();
  void saveUiState();
  void recordHistory(const QString& url, const QString& title);
  void toggleFavoriteForUrl(const QString& url, const QString& title,
                            const QString& favicon);
  void removeFavorite(const QString& url);
  void scheduleOverlay(const QString& type, const QJsonObject& params);
  void showOverlay(const QString& type, const QJsonObject& params);
  void closeOverlay();
  void openFindInPage();
  void scheduleApplyLayout();
  void applyLayout();
  void closeChromeView(CefRefPtr<ChromeUiView>& ui,
                       CefRefPtr<CefBrowserView>& view,
                       CefRefPtr<CefPanel> parent);
  void scheduleUpdateContent();
  void updateContent();
  QJsonObject stateJson() const;
  QJsonObject handleChromeApi(const QString& path, const QJsonObject& params);
  QJsonObject handleChromeAction(const QJsonObject& params);

  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefPanel> right_column_;
  CefRefPtr<CefPanel> content_;
  CefRefPtr<CefBoxLayout> root_layout_;
  CefRefPtr<CefBoxLayout> right_layout_;

  // HTML chrome views: top strip+toolbar (top mode), or toolbar + sidebar
  // (vertical tabs mode). Views are rebuilt when layout changes.
  CefRefPtr<ChromeUiView> top_ui_;
  CefRefPtr<CefBrowserView> top_ui_view_;
  ChromePart top_part_ = ChromePart::kTop;
  bool has_top_part_ = false;
  CefRefPtr<ChromeUiView> sidebar_ui_;
  CefRefPtr<CefBrowserView> sidebar_ui_view_;

  CefRefPtr<ChromeUiView> overlay_ui_;
  CefRefPtr<CefBrowserView> overlay_view_;
  CefRefPtr<CefOverlayController> overlay_controller_;
  QString overlay_type_;

  QList<FavoriteItem> favorites_;
  QList<HistoryItem> history_;
  QList<WorkspaceItem> workspaces_;
  int next_workspace_id_ = 1;
  QString search_engine_ = "bing";
  bool new_tab_blank_ = false;

  CefRefPtr<CefView> shown_view_;
  QList<CefRefPtr<CefView>> content_views_;
  QStringList initial_urls_;
  bool update_content_queued_ = false;
  bool apply_layout_queued_ = false;
  bool tabs_on_left_ = false;

  // QObject owns lifetime; CEF only holds a non-owning reference.
  void AddRef() const override { ref_count_.fetch_add(1); }
  bool Release() const override {
    ref_count_.fetch_sub(1);
    return false;
  }
  bool HasOneRef() const override { return ref_count_.load() == 1; }
  bool HasAtLeastOneRef() const override { return ref_count_.load() >= 1; }
  mutable std::atomic<int> ref_count_{0};
};
