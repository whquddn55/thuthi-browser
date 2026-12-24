#pragma once

#include <QByteArray>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>

// Runs the embedded scripts/pb-bridge.mjs with Node, so that the
// parallel-browser CLI and daemon can drive this browser without an extension.
// The bridge talks to our own sockets and dials out to the daemon's relay; the
// browser itself still opens no port.
class PbBridge : public QObject {
  Q_OBJECT

 public:
  static PbBridge* instance();

  // Names of our sockets, handed to the bridge through its environment.
  void setSockets(const QString& cdp, const QString& control);
  void setEnabled(bool enabled);
  bool enabled() const { return enabled_; }

  // off | starting | no-node | failed, or what the bridge itself reports:
  // waiting-browser | waiting-daemon | busy | connected
  QString state() const { return state_; }
  // For "busy": the browser that holds the daemon's relay.
  QString holder() const { return holder_; }

  // Ends the bridge and waits for it, before the sockets go away.
  void shutdown();

 signals:
  void changed();

 private:
  PbBridge();
  void launch();
  void readOutput();
  void setState(const QString& state, const QString& holder = QString());

  QProcess process_;
  QTimer restart_timer_;
  QByteArray output_;
  QString cdp_socket_;
  QString control_socket_;
  QString state_ = "off";
  QString holder_;
  bool enabled_ = false;
  bool stopping_ = false;
  int failures_ = 0;
};
