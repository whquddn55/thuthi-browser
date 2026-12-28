#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include "include/views/cef_label_button.h"
#include "include/views/cef_overlay_controller.h"
#include "include/views/cef_window.h"

// Where the link under the pointer leads, in the corner of the page. The browser
// draws it, not the page. It never takes focus.
class LinkAddress : public QObject {
  Q_OBJECT

 public:
  explicit LinkAddress(QObject* parent) : QObject(parent) {
    timer_.setSingleShot(true);
    timer_.callOnTimeout(this, &LinkAddress::update);
  }

  // |page| is where the page is in the window. An empty |url| takes it away.
  void show(CefRefPtr<CefWindow> window, const CefRect& page,
            const QString& url, bool dark);
  void hide();
  // Before the window goes.
  void detach();

 private:
  void create();
  void update();
  // The pointer got onto it: what is under it must stay within reach.
  void makeWay();

  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefPanel> panel_;
  CefRefPtr<CefLabelButton> label_;
  CefRefPtr<CefOverlayController> overlay_;
  CefRect page_;
  QString text_;
  bool dark_ = false;
  bool shown_ = false;
  bool on_the_right_ = false;
  QElapsedTimer moved_;
  QTimer timer_;
};
