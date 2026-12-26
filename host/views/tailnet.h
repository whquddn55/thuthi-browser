#pragma once

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>
#include <functional>

class QTcpSocket;

// The user's devices in Tailscale, and linking the phone.
//
// Only a computer can ask Tailscale who is there, so it looks for the phone and
// not the other way round. The app answers
// at kPhonePort of its Tailscale address, while it is in front and has no
// computer yet. Tailscale makes sure that an address belongs to its device, and
// the list says which devices are of the same account. The app cannot see that
// list, so it asks the user once. Then it gets a key and the port to call,
// and PhoneLink takes it from there.
//
// One line of JSON each: {app, k: hi, name} from here, {k: wait, v} and
// {k: no | yes} from the phone, {k: link, secret, port} from here.
class Tailnet : public QObject {
  Q_OBJECT

 public:
  static Tailnet* instance();

  void start();
  void shutdown();

  // {state: missing | off | on, name, address, auto, phone: "" | none | away |
  // silent | asked | refused | old, devices: [{name, os, address, online, path}]}
  QJsonObject json() const;
  // What the phone gets to see: it cannot find out by itself.
  QJsonObject forPhone() const;
  QString ownAddress() const { return self_.address; }  // empty while it is off
  // Whether this is a phone of the user's account, by the last reading.
  bool isPhone(const QString& address) const;

  // Reads the list again, and calls back when it is there or cannot be had.
  void read(std::function<void()> done = nullptr);
  // The user wants to know: reads, and looks for the phone more often again.
  void look();
  // Whether to look for a phone.
  void setAuto(bool on);

 signals:
  void changed();
  void wasRead();

 private:
  struct Device {
    QString id, name, os, address, path;
    bool online = false;
    bool operator==(const Device&) const = default;
  };

  Tailnet();
  bool wanted() const;
  void tick();
  void plan();
  void take(const QByteArray& status);
  void knock(const Device& phone);
  void hear(QTcpSocket* socket);
  void hangUp();
  void setPhone(const QString& state);

  QString state_ = "missing";
  Device self_;
  QList<Device> devices_;
  QString phone_;

  QProcess* process_ = nullptr;
  QList<std::function<void()>> waiting_;
  QElapsedTimer read_at_;
  QElapsedTimer since_;  // when the user last did something about it
  QTimer timer_;
  QList<QTcpSocket*> sockets_;
  bool old_app_ = false;
  bool over_ = false;
};
