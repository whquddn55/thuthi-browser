#include "views_window.h"

#include <QCoreApplication>

#include "browser_tab.h"
#include "browser_tabs.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_fill_layout.h"
#include "include/views/cef_button.h"
#include "include/views/cef_label_button.h"
#include "include/views/cef_panel.h"
#include "include/views/cef_textfield.h"
#include "include/views/cef_view.h"
#include "include/views/cef_window.h"

namespace {

enum ButtonId {
  kBack = 1,
  kForward = 2,
  kGo = 3,
  kNewTab = 4,
  kCloseTab = 5,
  kReload = 6,
  kTabBase = 1000,
};

CefRefPtr<CefLabelButton> makeButton(CefRefPtr<CefButtonDelegate> delegate,
                                     const QByteArray& text,
                                     int id) {
  CefRefPtr<CefLabelButton> button =
      CefLabelButton::CreateLabelButton(delegate, text.constData());
  button->SetID(id);
  return button;
}

QString tabLabel(BrowserTab* tab, bool active) {
  QString text = tab->title().isEmpty() ? tab->url() : tab->title();
  if (text.isEmpty()) {
    text = "about:blank";
  }
  if (text.size() > 22) {
    text = text.left(21) + "…";
  }
  return (active ? "● " : "  ") + text;
}

}  // namespace

ViewsWindow::ViewsWindow(QObject* parent) : QObject(parent) {
  BrowserTabs* tabs = BrowserTabs::instance();
  connect(tabs, &BrowserTabs::tabsChanged, this, &ViewsWindow::rebuildTabs);
  connect(tabs, &BrowserTabs::activeChanged, this,
          &ViewsWindow::updateContent);
  connect(tabs, &BrowserTabs::activeChanged, this, &ViewsWindow::updateAddress);
  connect(tabs, &BrowserTabs::activeMetaChanged, this,
          &ViewsWindow::updateAddress);
  connect(tabs, &BrowserTabs::tabWillDiscard, this, [this](int id) {
    BrowserTab* tab = BrowserTabs::instance()->tabById(id);
    if (!tab || !content_) return;
    CefRefPtr<CefBrowserView> view = tab->browserView();
    if (!view) return;
    content_->RemoveChildView(view);
    for (int i = content_views_.size() - 1; i >= 0; --i) {
      if (content_views_.at(i)->IsSame(view)) content_views_.removeAt(i);
    }
    if (shown_view_ && shown_view_->IsSame(view)) shown_view_ = nullptr;
  });
  connect(tabs, &BrowserTabs::tabBrowserReady, this, [this](int id) {
    BrowserTab* tab = BrowserTabs::instance()->activeTab();
    if (tab && tab->id() == id) {
      updateContent();
    }
  });
}

void ViewsWindow::Create(const QStringList& initialUrls) {
  initial_urls_ = initialUrls;
  CefWindow::CreateTopLevelWindow(CefRefPtr<CefWindowDelegate>(this));
}

void ViewsWindow::OnWindowCreated(CefRefPtr<CefWindow> window) {
  window_ = window;
  buildUi();
  window->Show();
  window->CenterWindow(CefSize(1200, 800));

  QStringList urls = initial_urls_;
  if (urls.isEmpty()) {
    urls.append("https://example.com");
  }
  for (const QString& url : urls) {
    BrowserTabs::instance()->createTab(url);
  }
  updateAddress();
}

void ViewsWindow::buildUi() {
  window_->SetTitle("thuthi-browser");

  CefBoxLayoutSettings root_settings{};
  root_settings.horizontal = 0;
  root_settings.between_child_spacing = 0;
  root_settings.inside_border_horizontal_spacing = 0;
  root_settings.inside_border_vertical_spacing = 0;
  CefRefPtr<CefBoxLayout> root_layout =
      window_->SetToBoxLayout(root_settings);

  // Tab strip
  tab_bar_ = CefPanel::CreatePanel(nullptr);
  CefBoxLayoutSettings tab_settings{};
  tab_settings.horizontal = 1;
  tab_settings.between_child_spacing = 4;
  tab_settings.inside_border_horizontal_spacing = 4;
  tab_settings.inside_border_vertical_spacing = 4;
  tab_bar_->SetToBoxLayout(tab_settings);
  tab_bar_->SetBackgroundColor(CefColorSetARGB(255, 22, 22, 21));

  // Toolbar
  toolbar_ = CefPanel::CreatePanel(nullptr);
  CefBoxLayoutSettings bar_settings{};
  bar_settings.horizontal = 1;
  bar_settings.between_child_spacing = 4;
  bar_settings.inside_border_horizontal_spacing = 6;
  bar_settings.inside_border_vertical_spacing = 4;
  bar_settings.cross_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
  CefRefPtr<CefBoxLayout> bar_layout = toolbar_->SetToBoxLayout(bar_settings);
  toolbar_->SetBackgroundColor(CefColorSetARGB(255, 36, 36, 34));

  toolbar_->AddChildView(makeButton(this, "<", kBack));
  toolbar_->AddChildView(makeButton(this, ">", kForward));
  address_ = CefTextfield::CreateTextfield(this);
  toolbar_->AddChildView(address_);
  bar_layout->SetFlexForView(address_, 1);
  toolbar_->AddChildView(makeButton(this, "Go", kGo));
  toolbar_->AddChildView(makeButton(this, "Reload", kReload));
  toolbar_->AddChildView(makeButton(this, "x", kCloseTab));

  // Content
  content_ = CefPanel::CreatePanel(nullptr);
  content_->SetToFillLayout();
  content_->SetBackgroundColor(CefColorSetARGB(255, 255, 255, 255));

  window_->AddChildView(tab_bar_);
  window_->AddChildView(toolbar_);
  window_->AddChildView(content_);
  root_layout->SetFlexForView(content_, 1);
}

void ViewsWindow::rebuildTabs() {
  if (!tab_bar_) {
    return;
  }
  for (const CefRefPtr<CefView>& view : tab_buttons_) {
    tab_bar_->RemoveChildView(view);
  }
  tab_buttons_.clear();

  const QList<BrowserTab*>& tabs = BrowserTabs::instance()->tabList();
  for (int i = 0; i < tabs.size(); ++i) {
    BrowserTab* tab = tabs.at(i);
    CefRefPtr<CefLabelButton> button = makeButton(
        this, tabLabel(tab, tab->isActive()).toUtf8(), kTabBase + i);
    tab_bar_->AddChildView(button);
    tab_buttons_.append(button);
  }
  CefRefPtr<CefLabelButton> plus = makeButton(this, "+", kNewTab);
  tab_bar_->AddChildView(plus);
  tab_buttons_.append(plus);
}

void ViewsWindow::updateAddress() {
  if (!address_ || !window_) {
    return;
  }
  CefRefPtr<CefView> focused = window_->GetFocusedView();
  if (focused && focused->IsSame(address_)) {
    return;
  }
  const QString url = BrowserTabs::instance()->activeUrl();
  address_->SetText(url.toUtf8().constData());
}

void ViewsWindow::updateContent() {
  if (!content_) {
    return;
  }
  BrowserTabs* tabs = BrowserTabs::instance();
  const QList<BrowserTab*>& list = tabs->tabList();

  // Add newly created tab views; keep background tab views attached and
  // hidden so their CloseBrowser (tab discard) completes normally.
  QList<CefRefPtr<CefView>> live;
  for (BrowserTab* tab : list) {
    CefRefPtr<CefBrowserView> view = tab->browserView();
    if (!view) {
      continue;
    }
    live.append(view);
    bool present = false;
    for (const CefRefPtr<CefView>& existing : content_views_) {
      if (existing->IsSame(view)) {
        present = true;
        break;
      }
    }
    if (!present) {
      content_->AddChildView(view);
      content_views_.append(view);
    }
    view->SetVisible(tab->isActive());
  }

  // Drop views whose tab was closed or discarded.
  for (int i = content_views_.size() - 1; i >= 0; --i) {
    const CefRefPtr<CefView>& existing = content_views_.at(i);
    bool stillLive = false;
    for (const CefRefPtr<CefView>& v : live) {
      if (v->IsSame(existing)) {
        stillLive = true;
        break;
      }
    }
    if (!stillLive) {
      content_->RemoveChildView(existing);
      content_views_.removeAt(i);
    }
  }
  shown_view_ = tabs->activeTab() ? tabs->activeTab()->browserView() : nullptr;
}

void ViewsWindow::OnButtonPressed(CefRefPtr<CefButton> button) {
  const int id = button ? button->GetID() : 0;
  BrowserTabs* tabs = BrowserTabs::instance();
  if (id == kBack) {
    tabs->goBack();
  } else if (id == kForward) {
    tabs->goForward();
  } else if (id == kGo) {
    tabs->navigate(address_->GetText().ToString().c_str());
  } else if (id == kReload) {
    tabs->reload();
  } else if (id == kNewTab) {
    tabs->createTab("about:blank");
  } else if (id == kCloseTab) {
    const int index = tabs->activeIndex();
    if (index >= 0) {
      tabs->closeTab(index);
    }
  } else if (id >= kTabBase) {
    tabs->setActiveIndex(id - kTabBase);
  }
}

bool ViewsWindow::OnKeyEvent(CefRefPtr<CefTextfield> textfield,
                             const CefKeyEvent& event) {
  const bool enter = (event.windows_key_code == 13 || event.character == 13);
  if (enter && (event.type == KEYEVENT_RAWKEYDOWN ||
                event.type == KEYEVENT_KEYDOWN ||
                event.type == KEYEVENT_CHAR)) {
    BrowserTabs::instance()->navigate(
        textfield->GetText().ToString().c_str());
    return true;
  }
  return false;
}

void ViewsWindow::OnWindowDestroyed(CefRefPtr<CefWindow> window) {
  window_ = nullptr;
  shown_view_ = nullptr;
  tab_buttons_.clear();
  BrowserTabs::instance()->setParentHandle(0);
  QCoreApplication::quit();
}
