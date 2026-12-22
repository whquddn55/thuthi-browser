#pragma once

#include <QQuickPaintedItem>

class CefView : public QQuickPaintedItem {
  Q_OBJECT

 public:
  explicit CefView(QQuickItem* parent = nullptr);

  void paint(QPainter* painter) override;

  Q_INVOKABLE qulonglong windowId() const;

 protected:
  void geometryChange(const QRectF& newGeometry,
                      const QRectF& oldGeometry) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void hoverMoveEvent(QHoverEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void keyReleaseEvent(QKeyEvent* event) override;
  void focusInEvent(QFocusEvent* event) override;
  void focusOutEvent(QFocusEvent* event) override;
};
