#include "cef_view.h"

#include <QHoverEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QQuickWindow>
#include <QWheelEvent>

#include "browser_tab.h"
#include "browser_tabs.h"
#include "include/cef_browser.h"

namespace {

int qtKeyToWindowsKey(int key, const QString& text) {
  switch (key) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
      return 13;
    case Qt::Key_Backspace:
      return 8;
    case Qt::Key_Tab:
      return 9;
    case Qt::Key_Escape:
      return 27;
    case Qt::Key_Left:
      return 37;
    case Qt::Key_Up:
      return 38;
    case Qt::Key_Right:
      return 39;
    case Qt::Key_Down:
      return 40;
    case Qt::Key_Delete:
      return 46;
    case Qt::Key_Home:
      return 36;
    case Qt::Key_End:
      return 35;
    case Qt::Key_PageUp:
      return 33;
    case Qt::Key_PageDown:
      return 34;
    default:
      break;
  }
  if (key >= Qt::Key_A && key <= Qt::Key_Z) {
    return key;
  }
  if (key >= 0x20 && key <= 0x7e) {
    return key;
  }
  if (!text.isEmpty()) {
    const ushort ch = text.at(0).toUpper().unicode();
    if (ch >= 0x20 && ch <= 0x7e) {
      return ch;
    }
  }
  return 0;
}

int toCefModifiers(Qt::KeyboardModifiers mods) {
  int result = EVENTFLAG_NONE;
  if (mods & Qt::ShiftModifier) {
    result |= EVENTFLAG_SHIFT_DOWN;
  }
  if (mods & Qt::ControlModifier) {
    result |= EVENTFLAG_CONTROL_DOWN;
  }
  if (mods & Qt::AltModifier) {
    result |= EVENTFLAG_ALT_DOWN;
  }
  if (mods & Qt::MetaModifier) {
    result |= EVENTFLAG_COMMAND_DOWN;
  }
  return result;
}

CefMouseEvent toCefMouseEvent(const QPointF& pos,
                              Qt::KeyboardModifiers mods) {
  CefMouseEvent event;
  event.x = static_cast<int>(pos.x());
  event.y = static_cast<int>(pos.y());
  event.modifiers = toCefModifiers(mods);
  return event;
}

CefRefPtr<CefBrowser> activeBrowser() {
  BrowserTab* tab = BrowserTabs::instance()->activeTab();
  return tab ? tab->browser() : nullptr;
}

}  // namespace

CefView::CefView(QQuickItem* parent) : QQuickPaintedItem(parent) {
  setOpaquePainting(true);
  setAcceptedMouseButtons(Qt::AllButtons);
  setAcceptHoverEvents(true);
  setFlag(ItemIsFocusScope, true);
  setFocus(true);

  connect(BrowserTabs::instance(), &BrowserTabs::activeFrameUpdated, this,
          [this]() { update(); });
  connect(BrowserTabs::instance(), &BrowserTabs::activeChanged, this, [this]() {
    update();
    if (hasActiveFocus()) {
      if (CefRefPtr<CefBrowser> browser = activeBrowser()) {
        browser->GetHost()->SetFocus(true);
      }
    }
  });
}

qulonglong CefView::windowId() const {
  if (QQuickWindow* w = window()) {
    return static_cast<qulonglong>(w->winId());
  }
  return 0;
}

void CefView::paint(QPainter* painter) {
  BrowserTab* tab = BrowserTabs::instance()->activeTab();
  if (tab && !tab->image().isNull()) {
    painter->drawImage(QPointF(0, 0), tab->image());
  } else {
    painter->fillRect(boundingRect(), QColor(0x1b, 0x1b, 0x19));
  }
}

void CefView::geometryChange(const QRectF& newGeometry,
                             const QRectF& oldGeometry) {
  QQuickPaintedItem::geometryChange(newGeometry, oldGeometry);
  BrowserTabs::instance()->setViewSize(qMax(1, qRound(newGeometry.width())),
                                       qMax(1, qRound(newGeometry.height())));
}

void CefView::mousePressEvent(QMouseEvent* event) {
  forceActiveFocus();
  CefRefPtr<CefBrowser> browser = activeBrowser();
  if (!browser) {
    return;
  }
  browser->GetHost()->SetFocus(true);
  CefMouseEvent cefEvent =
      toCefMouseEvent(event->position(), event->modifiers());
  CefBrowserHost::MouseButtonType button = MBT_LEFT;
  if (event->button() == Qt::RightButton) {
    button = MBT_RIGHT;
  } else if (event->button() == Qt::MiddleButton) {
    button = MBT_MIDDLE;
  }
  browser->GetHost()->SendMouseClickEvent(cefEvent, button, false, 1);
  event->accept();
}

void CefView::mouseReleaseEvent(QMouseEvent* event) {
  CefRefPtr<CefBrowser> browser = activeBrowser();
  if (!browser) {
    return;
  }
  CefMouseEvent cefEvent =
      toCefMouseEvent(event->position(), event->modifiers());
  CefBrowserHost::MouseButtonType button = MBT_LEFT;
  if (event->button() == Qt::RightButton) {
    button = MBT_RIGHT;
  } else if (event->button() == Qt::MiddleButton) {
    button = MBT_MIDDLE;
  }
  browser->GetHost()->SendMouseClickEvent(cefEvent, button, true, 1);
  event->accept();
}

void CefView::mouseMoveEvent(QMouseEvent* event) {
  CefRefPtr<CefBrowser> browser = activeBrowser();
  if (!browser) {
    return;
  }
  CefMouseEvent cefEvent =
      toCefMouseEvent(event->position(), event->modifiers());
  browser->GetHost()->SendMouseMoveEvent(cefEvent, false);
  event->accept();
}

void CefView::hoverMoveEvent(QHoverEvent* event) {
  CefRefPtr<CefBrowser> browser = activeBrowser();
  if (!browser) {
    return;
  }
  CefMouseEvent cefEvent =
      toCefMouseEvent(event->position(), event->modifiers());
  browser->GetHost()->SendMouseMoveEvent(cefEvent, false);
  event->accept();
}

void CefView::wheelEvent(QWheelEvent* event) {
  CefRefPtr<CefBrowser> browser = activeBrowser();
  if (!browser) {
    return;
  }
  CefMouseEvent cefEvent =
      toCefMouseEvent(event->position(), event->modifiers());
  const QPoint delta = event->angleDelta();
  browser->GetHost()->SendMouseWheelEvent(cefEvent, delta.x(), delta.y());
  event->accept();
}

void CefView::keyPressEvent(QKeyEvent* event) {
  CefRefPtr<CefBrowser> browser = activeBrowser();
  if (!browser) {
    event->ignore();
    return;
  }
  const QString text = event->text();
  const int vk = qtKeyToWindowsKey(event->key(), text);

  CefKeyEvent raw;
  raw.type = KEYEVENT_RAWKEYDOWN;
  raw.windows_key_code = vk;
  raw.native_key_code = vk;
  raw.modifiers = toCefModifiers(event->modifiers());
  raw.focus_on_editable_field = true;
  browser->GetHost()->SendKeyEvent(raw);

  if (!text.isEmpty()) {
    const QChar ch = text.at(0);
    if (ch.unicode() >= 0x20 && ch.unicode() != 0x7f) {
      CefKeyEvent charEvent;
      charEvent.type = KEYEVENT_CHAR;
      charEvent.windows_key_code = vk;
      charEvent.native_key_code = vk;
      charEvent.character = ch.unicode();
      charEvent.unmodified_character = ch.unicode();
      charEvent.modifiers = raw.modifiers;
      charEvent.focus_on_editable_field = true;
      browser->GetHost()->SendKeyEvent(charEvent);
    }
  }
  event->accept();
}

void CefView::keyReleaseEvent(QKeyEvent* event) {
  CefRefPtr<CefBrowser> browser = activeBrowser();
  if (!browser) {
    event->ignore();
    return;
  }
  CefKeyEvent keyUp;
  keyUp.type = KEYEVENT_KEYUP;
  keyUp.windows_key_code = qtKeyToWindowsKey(event->key(), event->text());
  keyUp.native_key_code = keyUp.windows_key_code;
  keyUp.modifiers = toCefModifiers(event->modifiers());
  browser->GetHost()->SendKeyEvent(keyUp);
  event->accept();
}

void CefView::focusInEvent(QFocusEvent* event) {
  QQuickPaintedItem::focusInEvent(event);
  if (CefRefPtr<CefBrowser> browser = activeBrowser()) {
    browser->GetHost()->SetFocus(true);
  }
}

void CefView::focusOutEvent(QFocusEvent* event) {
  QQuickPaintedItem::focusOutEvent(event);
  if (CefRefPtr<CefBrowser> browser = activeBrowser()) {
    browser->GetHost()->SetFocus(false);
  }
}
