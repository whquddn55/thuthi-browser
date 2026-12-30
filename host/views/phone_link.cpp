#include "phone_link.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QPointer>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSysInfo>
#include <QTcpSocket>
#include <QUrl>
#include <algorithm>
#include <cstring>

#include "all_tabs.h"
#include "app.h"
#include "browser_tab.h"
#include "logins_sync.h"
#include "monocypher.h"
#include "tailnet.h"
#include "user_data.h"

namespace {

constexpr quint16 kPort = 47815;
constexpr int kKeySize = 32;
constexpr int kSecretSize = 16;
constexpr int kNonceSize = 24;
constexpr int kMacSize = 16;
constexpr int kIdSize = 8;
constexpr int kMostBytes = 4 << 20;
constexpr int kLongestLine = 6 << 20;
constexpr int kLongestHello = 4096;
constexpr int kMostCallers = 4;
constexpr qint64 kTooOld = 24 * 3600 * 1000;
constexpr int kHelloTime = 10 * 1000;
constexpr int kLinkingTime = 60 * 1000;
constexpr int kSilence = 90 * 1000;  // the phone asks every 30 seconds
constexpr int kRetry = 60 * 1000;
constexpr int kKnownIds = 400;
constexpr int kKnownStates = 6;

const QByteArray kAbout = "thuthi-browser link 2";

QString LinkPath() { return ProfileDir() + "/thuthi-link.json"; }
qint64 Now() { return QDateTime::currentMSecsSinceEpoch(); }

const uint8_t* U8(const QByteArray& bytes) {
  return reinterpret_cast<const uint8_t*>(bytes.constData());
}
uint8_t* U8(QByteArray& bytes) {
  return reinterpret_cast<uint8_t*>(bytes.data());
}

QByteArray RandomBytes(int size) {
  QByteArray bytes(size, Qt::Uninitialized);
  QRandomGenerator::system()->generate(bytes.begin(), bytes.end());
  return bytes;
}

QByteArray Seal(const QByteArray& key, const QByteArray& plain) {
  QByteArray sealed = RandomBytes(kNonceSize);
  sealed.resize(kNonceSize + kMacSize + plain.size());
  uint8_t* out = U8(sealed);
  crypto_aead_lock(out + kNonceSize + kMacSize, out + kNonceSize, U8(key), out,
                   U8(kAbout), static_cast<size_t>(kAbout.size()), U8(plain),
                   static_cast<size_t>(plain.size()));
  return sealed;
}

QByteArray Open(const QByteArray& key, const QByteArray& sealed) {
  const qsizetype size = sealed.size() - kNonceSize - kMacSize;
  if (size < 0) return QByteArray();
  QByteArray plain(size, Qt::Uninitialized);
  const uint8_t* in = U8(sealed);
  if (crypto_aead_unlock(U8(plain), in + kNonceSize, U8(key), in, U8(kAbout),
                         static_cast<size_t>(kAbout.size()),
                         in + kNonceSize + kMacSize,
                         static_cast<size_t>(size)) != 0) {
    return QByteArray();
  }
  return plain;
}

bool IsWeb(const QString& url) {
  const QUrl parsed(url);
  return parsed.isValid() && !parsed.host().isEmpty() &&
         (parsed.scheme() == "https" || parsed.scheme() == "http");
}

}  // namespace

PhoneLink* PhoneLink::instance() {
  static PhoneLink* link = new PhoneLink();
  return link;
}

PhoneLink::PhoneLink() {
  for (QTimer* timer : {&retry_, &silence_, &linking_, &favorites_timer_}) {
    timer->setSingleShot(true);
  }
  favorites_timer_.setInterval(1500);
  connect(&server_, &QTcpServer::newConnection, this, &PhoneLink::called);
  connect(&favorites_timer_, &QTimer::timeout, this,
          &PhoneLink::syncFavorites);
  // Only while there is no address to be called at.
  connect(&retry_, &QTimer::timeout, this,
          []() { Tailnet::instance()->read(); });
  connect(&silence_, &QTimer::timeout, this, [this]() {
    if (phone_) phone_->abort();
  });
  connect(&linking_, &QTimer::timeout, this, [this]() {
    if (state_ == "linking") forget();
  });
}

// ------------------------------------------------------------------- the link

void PhoneLink::start() {
  load();
  UserData* data = UserData::instance();
  favorites_revision_ = data->favoritesRevision();
  connect(data, &UserData::changed, this, [this, data]() {
    if (favorites_revision_ == data->favoritesRevision()) return;
    favorites_revision_ = data->favoritesRevision();
    if (linked()) favorites_timer_.start();
  });
  connect(Tailnet::instance(), &Tailnet::wasRead, this, &PhoneLink::listen);
  if (linked()) favorites_timer_.start();
}

void PhoneLink::shutdown() {
  for (QTimer* timer : {&retry_, &silence_, &linking_, &favorites_timer_}) {
    timer->stop();
  }
  disconnect(Tailnet::instance(), nullptr, this, nullptr);
  server_.close();
  if (phone_) {
    phone_->disconnect(this);
    phone_->flush();
    phone_->close();
    phone_ = nullptr;
  }
}

QJsonObject PhoneLink::json() const {
  QJsonObject o;
  o["state"] = state_;
  if (!linked()) return o;
  o["name"] = name_;
  o["connected"] = phone_ != nullptr;
  o["favorites"] = sync_favorites_;
  o["logins"] = sync_logins_;
  o["waiting"] = static_cast<int>(
      std::count_if(outbox_.begin(), outbox_.end(), [](const Outgoing& out) {
        const QString kind = out.message["k"].toString();
        return kind == "page" || kind == "vault";
      }));
  if (tabs_known_) o["tabs"] = tabs_;
  return o;
}

QJsonObject PhoneLink::begin() {
  if (!idle()) return QJsonObject();
  secret_ = RandomBytes(kSecretSize);
  makeKeys();
  state_ = "linking";
  if (!listen()) {
    forget();
    return QJsonObject();
  }
  linking_.start(kLinkingTime);
  emit changed();
  return QJsonObject{{"k", "link"},
                     {"secret", QString::fromLatin1(secret_.toBase64())},
                     {"port", server_.serverPort()}};
}

void PhoneLink::unlink() {
  if (linked()) send({{"k", "bye"}});
  forget();
}

void PhoneLink::forget() {
  if (idle()) return;
  state_ = "none";
  for (QTimer* timer : {&retry_, &silence_, &linking_, &favorites_timer_}) {
    timer->stop();
  }
  server_.close();
  if (phone_) callers_.append(phone_);
  phone_ = nullptr;
  for (QTcpSocket* socket : std::exchange(callers_, {})) {
    socket->disconnect(this);
    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    socket->disconnectFromHost();  // after what is still to be written
    QTimer::singleShot(kHelloTime, socket, [socket]() {
      socket->abort();
      socket->deleteLater();
    });
  }
  for (QByteArray* key : {&secret_, &out_key_, &in_key_}) {
    if (!key->isEmpty()) {
      crypto_wipe(key->data(), static_cast<size_t>(key->size()));
    }
    key->clear();
  }
  outbox_.clear();
  name_.clear();
  known_.clear();
  agreed_.clear();
  told_.clear();
  states_.clear();
  state_order_.clear();
  sync_favorites_ = true;
  sync_logins_ = false;
  logins_seen_ = QJsonObject();
  logins_id_.clear();
  logins_sent_.clear();
  logins_told_.clear();
  tabs_ = QJsonArray();
  tabs_known_ = false;
  QFile::remove(LinkPath());
  emit changed();
}

void PhoneLink::setSyncFavorites(bool on) {
  if (!linked() || on == sync_favorites_) return;
  sync_favorites_ = on;
  sendSwitches();
  emit changed();
}

void PhoneLink::setSyncLogins(bool on) {
  if (!linked() || on == sync_logins_) return;
  sync_logins_ = on;
  sendSwitches();
  if (on) sendLogins();
  emit changed();
}

void PhoneLink::sendSwitches() {
  outbox_.removeIf([](const Outgoing& out) {
    return out.message["k"].toString() == "sync";
  });
  keep({{"k", "sync"}, {"favorites", sync_favorites_}, {"logins", sync_logins_}});
}

void PhoneLink::load() {
  QFile file(LinkPath());
  if (!file.open(QIODevice::ReadOnly)) return;
  const QJsonObject o = QJsonDocument::fromJson(file.readAll()).object();
  secret_ = QByteArray::fromBase64(o["secret"].toString().toLatin1());
  if (o["version"].toInt() != 2 || secret_.size() != kSecretSize) {
    // From when the two met at a server on the internet.
    secret_.clear();
    file.remove();
    return;
  }
  makeKeys();
  state_ = "linked";
  name_ = o["name"].toString();
  sync_favorites_ = o["favorites"].toBool(true);
  sync_logins_ = o["logins"].toBool();
  logins_seen_ = o["loginsSeen"].toObject();
  agreed_ = o["agreed"].toString();
  told_ = o["told"].toString();
  for (const QJsonValue& v : o["known"].toArray()) {
    known_.append(QByteArray::fromHex(v.toString().toLatin1()));
  }
  for (const QJsonValue& v : o["states"].toArray()) {
    const QString hash = v.toObject()["hash"].toString();
    states_.insert(hash, v.toObject()["items"].toArray());
    state_order_.append(hash);
  }
  for (const QJsonValue& v : o["outbox"].toArray()) {
    Outgoing out;
    out.id = QByteArray::fromHex(v.toObject()["id"].toString().toLatin1());
    out.message = v.toObject()["message"].toObject();
    if (out.id.size() == kIdSize) outbox_.append(out);
  }
  tabs_known_ = o.contains("tabs");
  tabs_ = o["tabs"].toArray();
}

void PhoneLink::save() {
  if (!linked()) return;
  QJsonObject o;
  o["version"] = 2;
  o["secret"] = QString::fromLatin1(secret_.toBase64());
  o["name"] = name_;
  o["favorites"] = sync_favorites_;
  o["logins"] = sync_logins_;
  o["loginsSeen"] = logins_seen_;
  o["agreed"] = agreed_;
  o["told"] = told_;
  QJsonArray known, states, outbox;
  for (const QByteArray& id : std::as_const(known_)) {
    known.append(QString::fromLatin1(id.toHex()));
  }
  for (const QString& hash : std::as_const(state_order_)) {
    states.append(QJsonObject{{"hash", hash}, {"items", states_[hash]}});
  }
  for (const Outgoing& out : std::as_const(outbox_)) {
    outbox.append(QJsonObject{{"id", QString::fromLatin1(out.id.toHex())},
                              {"message", out.message}});
  }
  o["known"] = known;
  o["states"] = states;
  o["outbox"] = outbox;
  if (tabs_known_) o["tabs"] = tabs_;
  QSaveFile file(LinkPath());
  if (!file.open(QIODevice::WriteOnly)) return;
  file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
  file.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
  file.commit();
}

void PhoneLink::makeKeys() {
  const auto key = [this](const char* use) {
    QByteArray made(kKeySize, Qt::Uninitialized);
    crypto_blake2b_keyed(U8(made), kKeySize, U8(secret_),
                         static_cast<size_t>(secret_.size()),
                         reinterpret_cast<const uint8_t*>(use),
                         std::strlen(use));
    return made;
  };
  out_key_ = key("key to phone");
  in_key_ = key("key to computer");
}

// ------------------------------------------------------------------ the phone

bool PhoneLink::listen() {
  if (idle()) return false;
  const QHostAddress address(Tailnet::instance()->ownAddress());
  if (server_.isListening() && server_.serverAddress() == address) return true;
  server_.close();
  // For the tests, which run side by side.
  bool given = false;
  const int port = qEnvironmentVariableIntValue("CB_LINK_PORT", &given);
  if (!address.isNull() &&
      server_.listen(address, given ? static_cast<quint16>(port) : kPort)) {
    retry_.stop();
    return true;
  }
  retry_.start(kRetry);
  return false;
}

void PhoneLink::called() {
  while (QTcpSocket* socket = server_.nextPendingConnection()) {
    if (callers_.size() >= kMostCallers) {
      socket->abort();
      socket->deleteLater();
      continue;
    }
    callers_.append(socket);
    socket->setReadBufferSize(kLongestLine + 1);
    connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
      callers_.removeAll(socket);
      socket->deleteLater();
      if (socket != phone_) return;
      phone_ = nullptr;
      silence_.stop();
      emit changed();
    });
    QTimer::singleShot(kHelloTime, socket, [this, socket]() {
      if (callers_.contains(socket)) socket->abort();
    });
    // The address is the device: Tailscale sees to that.
    const QString from = socket->peerAddress().toString();
    if (Tailnet::instance()->isPhone(from)) {
      admit(socket);
      continue;
    }
    const QPointer<QTcpSocket> waits = socket;
    Tailnet::instance()->read([this, waits, from]() {
      if (!waits || !callers_.contains(waits.data())) return;
      if (Tailnet::instance()->isPhone(from)) {
        admit(waits);
      } else {
        waits->abort();
      }
    });
  }
}

void PhoneLink::admit(QTcpSocket* socket) {
  connect(socket, &QTcpSocket::readyRead, this,
          [this, socket]() { hear(socket); });
  hear(socket);
}

void PhoneLink::hear(QTcpSocket* socket) {
  const QPointer<QTcpSocket> still = socket;
  while (still && socket->canReadLine()) {
    const QByteArray line = socket->readLine().trimmed();
    if (socket == phone_) silence_.start(kSilence);
    if (line.isEmpty()) {
      if (socket == phone_) socket->write("\n");
    } else if (!receive(socket, line)) {
      socket->abort();
      return;
    }
    if (socket != phone_ && !callers_.contains(socket)) return;  // it is over
  }
  if (still && !socket->canReadLine() &&
      socket->bytesAvailable() >
          (socket == phone_ ? kLongestLine : kLongestHello)) {
    socket->abort();
  }
}

// False if it is not from the phone, or makes no sense.
bool PhoneLink::receive(QTcpSocket* socket, const QByteArray& line) {
  if (socket != phone_ && line.size() > kLongestHello) return false;
  const QByteArray plain = Open(in_key_, QByteArray::fromBase64(line));
  if (plain.size() < kIdSize + 4) return false;
  const QByteArray id = plain.left(kIdSize);
  const QByteArray whole = plain.mid(kIdSize);
  const uint8_t* size = U8(whole);
  if (size[0] ||
      ((size[1] << 16) | (size[2] << 8) | size[3]) > kMostBytes) {
    return false;
  }
  const QJsonObject message =
      QJsonDocument::fromJson(qUncompress(whole)).object();
  const QString kind = message["k"].toString();
  const bool was_here = known_.contains(id);
  if (socket != phone_) {
    // Nobody gets in with something that was said before.
    if (kind != "hello" || was_here ||
        std::abs(static_cast<double>(Now()) - message["at"].toDouble()) >
            static_cast<double>(kTooOld)) {
      return false;
    }
  }
  if (!was_here) {
    known_.append(id);
    if (known_.size() > kKnownIds) known_.removeFirst();
    if (kind == "hello") {
      hello(socket, message);
    } else {
      handle(message);
    }
  }
  if (!linked()) return true;
  if (kind == "page" || kind == "favorites" || kind == "sync" ||
      kind == "logins") {
    send({{"k", "ack"}, {"of", QString::fromLatin1(id.toHex())}});
  }
  save();
  return true;
}

void PhoneLink::hello(QTcpSocket* socket, const QJsonObject& message) {
  callers_.removeAll(socket);
  if (phone_ && phone_ != socket) {
    // It came back before the old connection was seen to be dead.
    QTcpSocket* old = std::exchange(phone_, nullptr);
    old->abort();
  }
  phone_ = socket;
  silence_.start(kSilence);
  linking_.stop();
  // The app told the user about logins when it asked, if it knows of them.
  if (state_ == "linking") sync_logins_ = message["logins"].toBool();
  state_ = "linked";
  name_ = CleanFavoriteText(message["name"].toString()).left(60);
  if (name_.trimmed().isEmpty()) name_ = QStringLiteral("휴대폰");
  send({{"k", "hello"},
        {"name", QSysInfo::machineHostName()},
        {"favorites", sync_favorites_},
        {"logins", sync_logins_}});
  for (const Outgoing& out : std::as_const(outbox_)) write(out);
  emit changed();
}

void PhoneLink::handle(const QJsonObject& message) {
  const QString kind = message["k"].toString();
  if (kind == "bye") {
    forget();
    emit ended();
  } else if (kind == "ack") {
    const QByteArray of =
        QByteArray::fromHex(message["of"].toString().toLatin1());
    if (!of.isEmpty() && of == logins_id_) logins_told_ = logins_sent_;
    outbox_.removeIf([&of](const Outgoing& out) { return out.id == of; });
    emit changed();
  } else if (kind == "page") {
    const QString url = message["url"].toString();
    if (IsWeb(url)) {
      emit pageReceived(url, CleanFavoriteText(message["title"].toString()));
    }
  } else if (kind == "askTabs") {
    // Asked for whenever the app comes to the front.
    Tailnet::instance()->read([this]() { sendTabs(); });
    sendLogins();
  } else if (kind == "tabs") {
    tabs_ = QJsonArray();
    for (const QJsonValue& v : message["tabs"].toArray()) {
      const QString url = v.toObject()["u"].toString();
      if (!IsWeb(url) || tabs_.size() >= 200) continue;
      const QString title = CleanFavoriteText(v.toObject()["t"].toString());
      tabs_.append(QJsonObject{{"title", title.isEmpty() ? url : title},
                               {"url", url}});
    }
    tabs_known_ = true;
    emit changed();
  } else if (kind == "sync") {
    sync_favorites_ = message["favorites"].toBool();
    if (message.contains("logins")) {
      const bool was_on = std::exchange(sync_logins_, message["logins"].toBool());
      if (sync_logins_ && !was_on) sendLogins();
    }
    emit changed();
  } else if (kind == "logins") {
    if (!sync_logins_) return;
    TakeLogins(message["sites"].toArray(), logins_seen_,
               [this, secret = secret_](const QJsonObject& seen) {
                 if (!linked() || secret != secret_) return;
                 logins_seen_ = seen;
                 save();
               });
  } else if (kind == "favorites") {
    receiveFavorites(message);
  } else if (kind == "check" && sync_favorites_) {
    // Whether the two still agree on what they had last.
    const QString theirs = message["now"].toString();
    if (theirs != agreed_ && !states_.contains(theirs)) {
      send({{"k", "askFavorites"}});
    } else {
      agreed_ = theirs;
      told_.clear();
      syncFavorites();
    }
  }
}

// -------------------------------------------------------------------- sending

void PhoneLink::write(const Outgoing& out) {
  if (!phone_) return;
  QJsonObject message = out.message;
  message["at"] = static_cast<double>(Now());
  const QByteArray plain =
      out.id +
      qCompress(QJsonDocument(message).toJson(QJsonDocument::Compact));
  phone_->write(Seal(out_key_, plain).toBase64() + '\n');
}

void PhoneLink::send(const QJsonObject& message) {
  write({RandomBytes(kIdSize), message});
}

void PhoneLink::keep(const QJsonObject& message) {
  const Outgoing out{RandomBytes(kIdSize), message};
  outbox_.append(out);
  save();
  write(out);
}

void PhoneLink::sendTabs() {
  QJsonArray tabs;
  for (const BrowserTab* tab : AllTabs::instance()->scriptTabs()) {
    if (tab->isAside() || !IsWeb(tab->url()) || tabs.size() >= 200) continue;
    tabs.append(QJsonObject{{"t", tab->title()}, {"u", tab->url()}});
  }
  // The phone cannot ask Tailscale about the other devices.
  send({{"k", "tabs"},
        {"tabs", tabs},
        {"tailnet", Tailnet::instance()->forPhone()}});
}

bool PhoneLink::sendPage(const QString& url, const QString& title) {
  if (!linked() || !IsWeb(url)) return false;
  keep({{"k", "page"}, {"url", url}, {"title", title.left(300)}});
  emit changed();
  return true;
}

bool PhoneLink::sendVault() {
  QFile file(ProfileDir() + "/thuthi-vault.json");
  if (!linked() || !file.open(QIODevice::ReadOnly)) return false;
  // Encrypted as it is on the disk. The phone needs the vault's password too.
  const QString text = QString::fromUtf8(file.readAll());
  outbox_.removeIf([](const Outgoing& out) {
    return out.message["k"].toString() == "vault";
  });
  keep({{"k", "vault"}, {"file", text}});
  emit changed();
  return true;
}

void PhoneLink::sendLogins() {
  if (!linked() || !sync_logins_ || !phone_) return;
  GatherLogins([this, secret = secret_](const QJsonArray& sites) {
    if (!linked() || !sync_logins_ || !phone_ || secret != secret_) return;
    const QByteArray hash = QCryptographicHash::hash(
        QJsonDocument(sites).toJson(QJsonDocument::Compact),
        QCryptographicHash::Sha256);
    if (sites.isEmpty() || hash == logins_told_) return;
    logins_id_ = RandomBytes(kIdSize);
    logins_sent_ = hash;
    write({logins_id_, {{"k", "logins"}, {"sites", sites}}});
  });
}

void PhoneLink::askForTabs() { send({{"k", "askTabs"}}); }

// ------------------------------------------------------------------ favorites

void PhoneLink::rememberState(const QString& hash,
                              const SharedFavorites& items) {
  state_order_.removeAll(hash);
  state_order_.append(hash);
  states_[hash] = FavoritesToWire(items);
  while (state_order_.size() > kKnownStates) {
    states_.remove(state_order_.takeFirst());
  }
}

void PhoneLink::syncFavorites() {
  // The phone begins; before that there is nothing to have changed since.
  if (!linked() || !sync_favorites_ || agreed_.isEmpty()) return;
  const SharedFavorites mine = UserData::instance()->sharedFavorites();
  const QString now = FavoritesHash(mine);
  if (now == told_ || (told_.isEmpty() && now == agreed_)) return;
  QJsonArray from{agreed_};
  if (!told_.isEmpty()) from.append(told_);
  rememberState(now, mine);
  told_ = now;
  // Only the newest state is of use.
  outbox_.removeIf([](const Outgoing& out) {
    return out.message["k"].toString() == "favorites";
  });
  keep({{"k", "favorites"},
        {"from", from},
        {"items", FavoritesToWire(mine)}});
}

void PhoneLink::receiveFavorites(const QJsonObject& message) {
  if (!sync_favorites_) return;
  const SharedFavorites theirs = FavoritesFromWire(message["items"].toArray());
  const QString their_hash = FavoritesHash(theirs);
  UserData* data = UserData::instance();
  const SharedFavorites mine = data->sharedFavorites();
  SharedFavorites base;
  for (const QJsonValue& v : message["from"].toArray()) {
    if (!states_.contains(v.toString())) continue;
    base = FavoritesFromWire(states_[v.toString()]);
    break;
  }
  // Nobody deletes everything one by one. A phone that lost its data must not
  // take it from here as well.
  if (theirs.isEmpty() || mine.isEmpty()) base.clear();
  const SharedFavorites merged = MergeFavorites(base, mine, theirs);
  const QString merged_hash = FavoritesHash(merged);
  rememberState(their_hash, theirs);
  agreed_ = their_hash;
  if (merged_hash != FavoritesHash(mine)) data->adoptFavorites(merged);
  if (merged_hash == their_hash) {
    told_ = merged_hash;
    save();
  } else {
    told_.clear();
    syncFavorites();
  }
}
