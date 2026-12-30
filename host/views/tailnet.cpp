#include "tailnet.h"

#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTcpSocket>
#include <algorithm>

#include "phone_link.h"
#include "user_data.h"

namespace {

constexpr quint16 kPhonePort = 47815;  // Nearby.kt
constexpr int kVersion = 2;  // of what the two say to each other
constexpr int kConnectTime = 4000;
constexpr int kAnswerTime = 3 * 60 * 1000;  // the user may be asked first
constexpr int kReadTime = 5000;
constexpr int kFresh = 60 * 1000;
constexpr int kLongestLine = 4096;
constexpr int kMostDevices = 100;

QString Program() {
  const QString given = qEnvironmentVariable("CB_TAILSCALE");
  if (!given.isEmpty()) return given;
  const QString found = QStandardPaths::findExecutable("tailscale");
  if (!found.isEmpty()) return found;
  for (const char* path :
       {"/usr/local/bin/tailscale", "/opt/homebrew/bin/tailscale",
        "/Applications/Tailscale.app/Contents/MacOS/Tailscale",
        "C:/Program Files/Tailscale/tailscale.exe"}) {
    if (QFileInfo(QString::fromLatin1(path)).isExecutable()) {
      return QString::fromLatin1(path);
    }
  }
  return QString();
}

QString NameOf(const QJsonObject& node) {
  // Phones often call themselves localhost.
  const QString host = node["HostName"].toString().trimmed();
  if (!host.isEmpty() && host != "localhost") return host.left(60);
  return node["DNSName"].toString().section('.', 0, 0).left(60);
}

QString AddressOf(const QJsonObject& node) {
  const QJsonArray all = node["TailscaleIPs"].toArray();
  for (const QJsonValue& v : all) {
    if (v.toString().contains('.')) return v.toString();
  }
  return all.isEmpty() ? QString() : all.first().toString();
}

}  // namespace

Tailnet* Tailnet::instance() {
  static Tailnet* tailnet = new Tailnet();
  return tailnet;
}

Tailnet::Tailnet() {
  timer_.setSingleShot(true);
  connect(&timer_, &QTimer::timeout, this, &Tailnet::tick);
}

void Tailnet::start() {
  // Once linked, nothing here runs until somebody looks at the list.
  connect(PhoneLink::instance(), &PhoneLink::changed, this, &Tailnet::plan);
  connect(PhoneLink::instance(), &PhoneLink::ended, this,
          [this]() { setAuto(false); });
  look();
}

void Tailnet::shutdown() {
  over_ = true;
  timer_.stop();
  waiting_.clear();
  hangUp();
  if (process_) {
    process_->disconnect(this);
    process_->kill();
    process_->waitForFinished(1000);
  }
}

QJsonObject Tailnet::json() const {
  QJsonObject o = forPhone();
  o["state"] = state_;
  o["auto"] = UserData::instance()->settings().link_phone;
  o["phone"] = phone_;
  return o;
}

QJsonObject Tailnet::forPhone() const {
  QJsonArray devices;
  if (state_ == "on") {
    for (const Device& device : devices_) {
      devices.append(QJsonObject{{"name", device.name},
                                 {"os", device.os},
                                 {"address", device.address},
                                 {"online", device.online},
                                 {"path", device.path}});
    }
  }
  return QJsonObject{
      {"name", self_.name}, {"address", self_.address}, {"devices", devices}};
}

// ------------------------------------------------------------------- the list

void Tailnet::read(std::function<void()> done) {
  if (over_) return;
  if (done) waiting_.append(std::move(done));
  if (process_) return;
  const auto finish = [this]() {
    read_at_.start();
    emit wasRead();
    for (const auto& call : std::exchange(waiting_, {})) call();
  };
  const QString program = Program();
  if (program.isEmpty()) {
    take(QByteArray());
    finish();
    return;
  }
  process_ = new QProcess(this);
  QProcess* process = process_;
  QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
  environment.insert("TAILSCALE_BE_CLI", "1");  // the app of macOS is both
  process->setProcessEnvironment(environment);
  process->setStandardErrorFile(QProcess::nullDevice());
  const auto over = [this, process, finish](bool fine) {
    if (process_ != process) return;
    process_ = nullptr;
    process->deleteLater();
    take(fine ? process->readAllStandardOutput() : QByteArray("{}"));
    finish();
  };
  connect(process, &QProcess::finished, this,
          [over](int, QProcess::ExitStatus status) {
            over(status == QProcess::NormalExit);
          });
  connect(process, &QProcess::errorOccurred, this,
          [over](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) over(false);
          });
  QTimer::singleShot(kReadTime, process, [process]() { process->kill(); });
  process->start(program, {"status", "--json"}, QIODevice::ReadOnly);
}

void Tailnet::take(const QByteArray& status) {
  const QString old_state = state_;
  const Device old_self = self_;
  const QList<Device> old_devices = devices_;
  const QJsonObject o = QJsonDocument::fromJson(status).object();
  state_ = status.isEmpty()                              ? "missing"
           : o["BackendState"].toString() == "Running" ? "on"
                                                         : "off";
  self_ = Device();
  devices_.clear();
  if (state_ == "on") {
    const QJsonObject self = o["Self"].toObject();
    self_.name = NameOf(self);
    self_.address = AddressOf(self);
    const double user = self["UserID"].toDouble();
    const QJsonObject peers = o["Peer"].toObject();
    for (const QJsonValue& v : peers) {
      const QJsonObject peer = v.toObject();
      // Only the user's own. Not what others share, nor servers with a tag,
      // which belong to nobody.
      if (!user || peer["UserID"].toDouble() != user ||
          peer["ShareeNode"].toBool() || !peer["Tags"].toArray().isEmpty()) {
        continue;
      }
      Device device;
      device.id = peer["ID"].toString();
      device.name = NameOf(peer);
      device.os = peer["OS"].toString();
      device.address = AddressOf(peer);
      device.online = peer["Online"].toBool();
      if (device.online && peer["Active"].toBool()) {
        device.path = peer["CurAddr"].toString().isEmpty() ? "relay" : "direct";
      }
      if (!device.address.isEmpty()) devices_.append(device);
    }
    std::sort(devices_.begin(), devices_.end(),
              [](const Device& a, const Device& b) {
                if (a.online != b.online) return a.online;
                return a.name.localeAwareCompare(b.name) < 0;
              });
    if (devices_.size() > kMostDevices) devices_.resize(kMostDevices);
  }
  if (state_ != old_state || self_ != old_self || devices_ != old_devices) {
    emit changed();
  }
}

// ------------------------------------------------------------------ the phone

bool Tailnet::isPhone(const QString& address) const {
  return std::any_of(devices_.begin(), devices_.end(),
                     [&address](const Device& device) {
                       return device.os == "android" &&
                              device.address == address;
                     });
}

bool Tailnet::wanted() const {
  return !over_ && UserData::instance()->settings().link_phone &&
         PhoneLink::instance()->idle() && !old_app_;
}

void Tailnet::look() {
  since_.start();
  old_app_ = false;
  read([this]() {
    if (wanted()) tick();
  });
}

void Tailnet::setAuto(bool on) {
  if (on != UserData::instance()->settings().link_phone) {
    UserData::instance()->setSetting("linkPhone", on ? "1" : "0");
  }
  hangUp();
  setPhone(QString());
  if (on) {
    look();
  } else {
    timer_.stop();
  }
  emit changed();
}

void Tailnet::plan() {
  if (!wanted()) {
    timer_.stop();
    if (PhoneLink::instance()->linked()) {
      hangUp();
      setPhone(QString());
    }
    return;
  }
  if (timer_.isActive()) return;
  // Each knock wakes the phone, so less often after a while. But the app only
  // answers while it is in front, which is often for less than a minute.
  const qint64 minutes = since_.isValid() ? since_.elapsed() / 60000 : 0;
  timer_.start(state_ != "on"      ? 60 * 1000
               : minutes < 24 * 60 ? 15 * 1000
                                   : 30 * 1000);
}

void Tailnet::tick() {
  if (!wanted()) return;
  if (!read_at_.isValid() || read_at_.elapsed() > kFresh) {
    read([this]() {
      if (wanted()) tick();
    });
    return;
  }
  bool any = false, online = false;
  for (const Device& device : std::as_const(devices_)) {
    if (device.os != "android") continue;
    any = true;
    online = online || device.online;
    if (device.online) knock(device);
  }
  if (!online) setPhone(any ? "away" : "none");
  timer_.stop();
  plan();
}

void Tailnet::knock(const Device& phone) {
  for (const QTcpSocket* socket : std::as_const(sockets_)) {
    if (socket->property("device").toString() == phone.id) return;
  }
  QTcpSocket* socket = new QTcpSocket(this);
  sockets_.append(socket);
  socket->setProperty("device", phone.id);
  socket->setProxy(QNetworkProxy::NoProxy);
  socket->setReadBufferSize(2 * kLongestLine);
  connect(socket, &QTcpSocket::connected, this, [socket]() {
    const QJsonObject hi{{"app", "thuthi-browser"},
                         {"k", "hi"},
                         {"name", QSysInfo::machineHostName()}};
    socket->write(QJsonDocument(hi).toJson(QJsonDocument::Compact) + '\n');
    QTimer::singleShot(kAnswerTime, socket, [socket]() { socket->abort(); });
  });
  connect(socket, &QTcpSocket::readyRead, this,
          [this, socket]() { hear(socket); });
  connect(socket, &QTcpSocket::stateChanged, this,
          [this, socket](QAbstractSocket::SocketState state) {
            if (state != QAbstractSocket::UnconnectedState) return;
            if (!sockets_.removeOne(socket)) return;
            socket->deleteLater();
            if (sockets_.isEmpty() && wanted()) setPhone("silent");
          });
  QTimer::singleShot(kConnectTime, socket, [socket]() {
    if (socket->state() != QAbstractSocket::ConnectedState) socket->abort();
  });
  // For the tests, which have no Tailscale.
  bool given = false;
  const int port = qEnvironmentVariableIntValue("CB_PHONE_PORT", &given);
  socket->connectToHost(QHostAddress(phone.address),
                        given ? static_cast<quint16>(port) : kPhonePort);
}

void Tailnet::hear(QTcpSocket* socket) {
  while (socket->canReadLine()) {
    const QJsonObject line =
        QJsonDocument::fromJson(socket->readLine(kLongestLine)).object();
    const QString said = line["k"].toString();
    if (said == "wait" && line["v"].toInt() != kVersion) {
      hangUp();
      old_app_ = true;  // until the user looks at it again
      timer_.stop();
      setPhone("old");
      return;
    }
    if (said == "wait") {
      setPhone("asked");
    } else if (said == "no") {
      setAuto(false);
      setPhone("refused");
      return;
    } else if (said == "yes" && wanted()) {
      const QJsonObject reply = PhoneLink::instance()->begin();
      if (reply.isEmpty()) {
        socket->abort();
        return;
      }
      socket->write(QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n');
      setPhone(QString());
      return;
    }
  }
  if (socket->bytesAvailable() > kLongestLine) socket->abort();
}

void Tailnet::hangUp() {
  for (QTcpSocket* socket : std::exchange(sockets_, {})) {
    socket->disconnect(this);
    socket->disconnectFromHost();
    socket->deleteLater();
  }
}

void Tailnet::setPhone(const QString& state) {
  if (phone_ == state) return;
  phone_ = state;
  emit changed();
}
