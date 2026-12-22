#pragma once

#include <QObject>
#include <QStringList>
#include <atomic>

#include "include/cef_browser.h"
#include "include/views/cef_button.h"
#include "include/views/cef_button_delegate.h"
#include "include/views/cef_panel.h"
#include "include/views/cef_textfield.h"
#include "include/views/cef_textfield_delegate.h"
#include "include/views/cef_window.h"
#include "include/views/cef_window_delegate.h"

class ViewsWindow : public QObject,
                    public CefWindowDelegate,
                    public CefButtonDelegate,
                    public CefTextfieldDelegate {
  Q_OBJECT

 public:
  explicit ViewsWindow(QObject* parent = nullptr);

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

  // CefButtonDelegate
  void OnButtonPressed(CefRefPtr<CefButton> button) override;

  // CefTextfieldDelegate
  bool OnKeyEvent(CefRefPtr<CefTextfield> textfield,
                  const CefKeyEvent& event) override;

 private:
  void buildUi();
  void rebuildTabs();
  void updateAddress();
  void updateContent();

  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefPanel> tab_bar_;
  CefRefPtr<CefPanel> toolbar_;
  CefRefPtr<CefPanel> content_;
  CefRefPtr<CefTextfield> address_;
  CefRefPtr<CefView> shown_view_;
  QList<CefRefPtr<CefView>> content_views_;
  QList<CefRefPtr<CefView>> tab_buttons_;
  QStringList initial_urls_;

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
