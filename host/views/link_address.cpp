#include "link_address.h"

#include <QCoreApplication>
#include <QUrl>
#include <algorithm>
#include <functional>

#include "chrome_ui.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_panel.h"

namespace {

constexpr int kShowAfter = 80;   // ms, so that crossing a page does not flicker
constexpr int kHideAfter = 150;  // long enough to get to the next link
constexpr int kHeight = 24;
constexpr int kMaxLength = 400;

class Watcher : public CefButtonDelegate {
 public:
  explicit Watcher(std::function<void()> entered)
      : entered_(std::move(entered)) {}
  void OnButtonPressed(CefRefPtr<CefButton> button) override {}
  void OnButtonStateChanged(CefRefPtr<CefButton> button) override {
    if (button->GetState() != CEF_BUTTON_STATE_HOVERED) return;
    QMetaObject::invokeMethod(QCoreApplication::instance(), entered_,
                              Qt::QueuedConnection);
  }

 private:
  const std::function<void()> entered_;
  IMPLEMENT_REFCOUNTING(Watcher);
};

// Letters instead of %EA%B0%80, except for those that could hide something. The
// name of the site stays as it is: lookalikes would pass for another one.
QString Readable(const QString& url) {
  const int host = url.indexOf("://");
  const int path = host < 0 ? 0 : url.indexOf('/', host + 3);
  if (path < 0) return url;
  QString shown = url.left(path);
  for (const char32_t c :
       QUrl::fromPercentEncoding(url.mid(path).toUtf8()).toUcs4()) {
    const bool plain =
        QChar::isPrint(c) && !QChar::isSpace(c) &&
        QChar::category(c) != QChar::Other_Format && c != 0xFFFD;
    const QString letter = QString::fromUcs4(&c, 1);
    shown += plain ? letter
                   : QString::fromLatin1(QUrl::toPercentEncoding(letter));
  }
  return shown;
}

}  // namespace

void LinkAddress::show(CefRefPtr<CefWindow> window, const CefRect& page,
                       const QString& url, bool dark) {
  if (url.isEmpty() || !window) {
    hide();
    return;
  }
  window_ = window;
  page_ = page;
  dark_ = dark;
  text_ = Readable(url.left(kMaxLength));
  if (shown_) {
    timer_.stop();
    update();
  } else {
    timer_.start(kShowAfter);
  }
}

void LinkAddress::hide() {
  text_.clear();
  if (shown_) {
    timer_.start(kHideAfter);
  } else {
    timer_.stop();
  }
}

void LinkAddress::detach() {
  timer_.stop();
  shown_ = false;
  overlay_ = nullptr;
  label_ = nullptr;
  panel_ = nullptr;
  window_ = nullptr;
}

void LinkAddress::create() {
  panel_ = CefPanel::CreatePanel(nullptr);
  CefBoxLayoutSettings line{};
  line.horizontal = 1;
  line.inside_border_insets = {1, 0, 0, 1};  // the edges towards the page
  CefRefPtr<CefBoxLayout> layout = panel_->SetToBoxLayout(line);
  label_ = CefLabelButton::CreateLabelButton(
      new Watcher([self = QPointer(this)]() {
        if (self) self->makeWay();
      }),
      CefString());
  label_->SetInkDropEnabled(false);
  label_->SetFocusable(false);
#if defined(OS_LINUX)
  // As in the pages of the browser. The other systems have it by default.
  label_->SetFontList("Noto Sans, Noto Sans CJK KR, 12px");
#endif
  panel_->AddChildView(label_);
  layout->SetFlexForView(label_, 1);
  overlay_ = window_->AddOverlayView(panel_, CEF_DOCKING_MODE_CUSTOM, false);
}

void LinkAddress::update() {
  if (text_.isEmpty()) {
    shown_ = false;
    if (overlay_) overlay_->SetVisible(false);
    return;
  }
  if (!overlay_) create();
  if (!overlay_) return;
  if (on_the_right_ && !shown_ && moved_.hasExpired(2000)) {
    on_the_right_ = false;
  }
  panel_->SetBackgroundColor(ChromeLineColor(dark_));
  label_->SetBackgroundColor(ChromeSurfaceColor(dark_));
  label_->SetEnabledTextColors(ChromeTextColor(dark_));
  label_->SetMaximumSize(CefSize(0, 0));
  label_->SetText(text_.toStdString());
  const int widest = std::max(120, page_.width / 2);
  const int width =
      std::min(widest, label_->GetPreferredSize().width + 1);
  overlay_->SetBounds(
      CefRect(on_the_right_ ? page_.x + page_.width - width : page_.x,
              page_.y + page_.height - kHeight, width, kHeight));
  if (!shown_) overlay_->SetVisible(true);
  shown_ = true;
}

void LinkAddress::makeWay() {
  if (!shown_) return;
  on_the_right_ = !on_the_right_;
  moved_.start();
  // The pointer has left the link as well, which is about to be told.
  if (!text_.isEmpty()) update();
}
