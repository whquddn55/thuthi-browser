#pragma once

#include <QByteArray>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>

// Runs the embedded agent/bridge.mjs with Node, so that agents can drive this
// browser with the parallel-browser command. Everything goes through sockets of
// this user; neither the browser nor the bridge opens a port.
class PbBridge : public QObject {
  Q_OBJECT

 public:
  static PbBridge* instance();

  // Names of our sockets, handed to the bridge through its environment.
  void setSockets(const QString& cdp, const QString& control);
  void setEnabled(bool enabled);
  bool enabled() const { return enabled_; }

  // off | starting | no-node | failed, or what the bridge itself reports:
  // waiting-browser | ready
  QString state() const { return state_; }
  // The other browser that the daemon of the parallel-browser plugin is using.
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
