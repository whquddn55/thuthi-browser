#include "phone_link.h"

#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSysInfo>
#include <QUrl>
#include <algorithm>
#include <cstring>
#include <functional>

#include "all_tabs.h"
#include "app.h"
#include "browser_tab.h"
#include "monocypher.h"
#include "tailnet.h"
#include "user_data.h"

namespace {

constexpr char kDefaultRelay[] = "https://ntfy.sh";
constexpr int kKeySize = 32;
constexpr int kSecretSize = 16;
constexpr int kNonceSize = 24;
constexpr int kMacSize = 16;
constexpr int kIdSize = 8;
// The relay takes 4096 characters, which is 3072 bytes in base64.
constexpr int kPartSize = 2990;
constexpr int kMostParts = 120;
constexpr int kMostBytes = 4 << 20;
// The relay keeps messages for 12 hours.
constexpr qint64 kHour = 3600 * 1000;
constexpr qint64 kPostAgainAfter = 11 * kHour;
constexpr qint64 kTooOld = 24 * kHour;
// It says that it is still there every 45 seconds.
constexpr int kSilence = 130 * 1000;
constexpr int kPairingTime = 10 * 60 * 1000;
constexpr int kKnownIds = 400;
constexpr int kKnownStates = 6;

const QByteArray kAbout = "thuthi-browser link 1";
constexpr char kBase32[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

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

QString ToBase32(const QByteArray& bytes) {
  QString text;
  int bits = 0, held = 0;
  for (const char c : bytes) {
    held = (held << 8) | static_cast<uint8_t>(c);
    for (bits += 8; bits >= 5; bits -= 5) {
      text += QChar(kBase32[(held >> (bits - 5)) & 31]);
    }
    held &= (1 << bits) - 1;
  }
  if (bits > 0) text += QChar(kBase32[(held << (5 - bits)) & 31]);
  return text;
}

bool IsWeb(const QString& url) {
  const QUrl parsed(url);
  return parsed.isValid() && !parsed.host().isEmpty() &&
         (parsed.scheme() == "https" || parsed.scheme() == "http");
}

// A request to the relay. Everything is on the main thread, which is the one
// that CEF calls back on.
class RelayRequest : public CefURLRequestClient {
 public:
  RelayRequest(std::function<void(const QByteArray&)> data,
               std::function<void(int)> done)
      : data_(std::move(data)), done_(std::move(done)) {}

  static CefRefPtr<CefURLRequest> Send(const QString& url,
                                       const QByteArray& body,
                                       CefRefPtr<RelayRequest> client) {
    CefRefPtr<CefRequest> request = CefRequest::Create();
    request->SetURL(url.toStdString());
    if (!body.isEmpty()) {
      request->SetMethod("POST");
      CefRefPtr<CefPostDataElement> element = CefPostDataElement::Create();
      element->SetToBytes(static_cast<size_t>(body.size()), body.constData());
      CefRefPtr<CefPostData> post = CefPostData::Create();
      post->AddElement(element);
      request->SetPostData(post);
      request->SetHeaderByName("Content-Type", "text/plain", true);
      // Not on to Google's servers.
      request->SetHeaderByName("Firebase", "no", true);
    }
    // No cookies, no cache, and to nowhere else than where the user said.
    request->SetFlags(UR_FLAG_DISABLE_CACHE | UR_FLAG_STOP_ON_REDIRECT);
    return CefURLRequest::Create(request, client, nullptr);
  }

  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    CefRefPtr<CefResponse> response = request->GetResponse();
    const bool through = request->GetRequestStatus() == UR_SUCCESS && response;
    done_(through ? response->GetStatus() : 0);
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {
  }
  void OnDownloadData(CefRefPtr<CefURLRequest> request,
                      const void* data,
                      size_t size) override {
    data_(QByteArray(static_cast<const char*>(data),
                     static_cast<qsizetype>(size)));
  }
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&,
                          const CefString&,
                          CefRefPtr<CefAuthCallback>) override {
    return false;
  }

 private:
  std::function<void(const QByteArray&)> data_;
  std::function<void(int)> done_;
  IMPLEMENT_REFCOUNTING(RelayRequest);
};

}  // namespace

PhoneLink* PhoneLink::instance() {
  static PhoneLink* link = new PhoneLink();
  return link;
}

PhoneLink::PhoneLink() {
  for (QTimer* timer :
       {&retry_, &silence_, &pairing_, &post_retry_, &favorites_timer_}) {
    timer->setSingleShot(true);
  }
  favorites_timer_.setInterval(3000);
  connect(&retry_, &QTimer::timeout, this, &PhoneLink::listen);
  connect(&silence_, &QTimer::timeout, this, &PhoneLink::listen);
  connect(&post_retry_, &QTimer::timeout, this, &PhoneLink::postNext);
  connect(&favorites_timer_, &QTimer::timeout, this,
          &PhoneLink::syncFavorites);
  // A key nobody used must not stay good.
  connect(&pairing_, &QTimer::timeout, this, [this]() {
    if (state_ == "pairing") unlink();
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
  if (!linked()) return;
  listen();
  postNext();
  favorites_timer_.start();
}

void PhoneLink::shutdown() {
  stopListening();
  ++generation_;
  if (post_) post_->Cancel();
  post_ = nullptr;
  for (QTimer* timer : {&pairing_, &post_retry_, &favorites_timer_}) {
    timer->stop();
  }
}

QJsonObject PhoneLink::json() const {
  QJsonObject o;
  o["state"] = state_;
  if (state_ == "none") return o;
  o["name"] = name_;
  o["problem"] = problem_;
  o["relay"] = QUrl(relay_).host();
  o["favorites"] = sync_favorites_;
  int waiting = 0;
  for (const Outgoing& out : outbox_) {
    if (out.until_read) ++waiting;
  }
  o["waiting"] = waiting;
  if (tabs_known_) o["tabs"] = tabs_;
  return o;
}

QString PhoneLink::pair(const QString& relay) {
  QString address = relay.trimmed();
  while (address.endsWith('/')) address.chop(1);
  if (address.isEmpty()) {
    address = qEnvironmentVariable("CB_LINK_RELAY", kDefaultRelay);
  }
  if (!address.contains("://")) address.prepend("https://");
  if (!IsWeb(address)) return QString();
  unlink();
  relay_ = address;
  secret_ = RandomBytes(kSecretSize);
  makeKeys();
  state_ = "pairing";
  pairing_.start(kPairingTime);
  listen();
  emit changed();

  // One byte more tells a mistyped code from a right one.
  uint8_t check = 0;
  crypto_blake2b(&check, 1, U8(secret_), kSecretSize);
  const QString text = ToBase32(secret_ + static_cast<char>(check));
  QString code = "THB1";
  for (int i = 0; i < text.size(); i += 4) code += '-' + text.mid(i, 4);
  if (relay_ != kDefaultRelay) code += ' ' + relay_;
  return code;
}

void PhoneLink::unlink() {
  if (state_ == "none") return;
  if (linked()) {
    // Goodbye needs the key once more, and nobody waits for the outcome.
    QJsonObject bye;
    bye["k"] = "bye";
    bye["at"] = static_cast<double>(Now());
    const QByteArray plain =
        RandomBytes(kIdSize) + '\0' + '\1' +
        qCompress(QJsonDocument(bye).toJson(QJsonDocument::Compact));
    RelayRequest::Send(relay_ + '/' + out_topic_,
                       Seal(out_key_, plain).toBase64(),
                       new RelayRequest([](const QByteArray&) {}, [](int) {}));
  }
  forget();
}

void PhoneLink::forget() {
  stopListening();
  ++generation_;
  if (post_) post_->Cancel();
  post_ = nullptr;
  posting_.clear();
  chunks_.clear();
  outbox_.clear();
  pairing_.stop();
  post_retry_.stop();
  favorites_timer_.stop();
  for (QByteArray* key : {&secret_, &out_key_, &in_key_}) {
    if (!key->isEmpty()) {
      crypto_wipe(key->data(), static_cast<size_t>(key->size()));
    }
    key->clear();
  }
  state_ = "none";
  name_.clear();
  problem_.clear();
  since_.clear();
  last_seen_.clear();
  known_.clear();
  parts_.clear();
  agreed_.clear();
  told_.clear();
  states_.clear();
  state_order_.clear();
  sync_favorites_ = true;
  tabs_ = QJsonArray();
  tabs_known_ = false;
  failures_ = post_failures_ = 0;
  QFile::remove(LinkPath());
  emit changed();
}

void PhoneLink::setSyncFavorites(bool on) {
  if (!linked() || on == sync_favorites_) return;
  sync_favorites_ = on;
  QJsonObject o;
  o["k"] = "sync";
  o["favorites"] = on;
  send(o);
  save();
  emit changed();
}

void PhoneLink::load() {
  QFile file(LinkPath());
  if (!file.open(QIODevice::ReadOnly)) return;
  const QJsonObject o = QJsonDocument::fromJson(file.readAll()).object();
  secret_ = QByteArray::fromBase64(o["secret"].toString().toLatin1());
  relay_ = o["relay"].toString();
  if (secret_.size() != kSecretSize || !IsWeb(relay_)) return;
  makeKeys();
  state_ = "linked";
  name_ = o["name"].toString();
  since_ = last_seen_ = o["since"].toString();
  sync_favorites_ = o["favorites"].toBool(true);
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
    const QJsonObject from = v.toObject();
    Outgoing out;
    out.id = QByteArray::fromHex(from["id"].toString().toLatin1());
    out.message = from["message"].toObject();
    out.posted = static_cast<qint64>(from["posted"].toDouble());
    out.until_read = from["untilRead"].toBool();
    if (out.id.size() == kIdSize) outbox_.append(out);
  }
  tabs_known_ = o.contains("tabs");
  tabs_ = o["tabs"].toArray();
}

void PhoneLink::save() {
  if (!linked()) return;
  QJsonObject o;
  o["secret"] = QString::fromLatin1(secret_.toBase64());
  o["relay"] = relay_;
  o["name"] = name_;
  o["since"] = since_;
  o["favorites"] = sync_favorites_;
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
                              {"message", out.message},
                              {"posted", static_cast<double>(out.posted)},
                              {"untilRead", out.until_read}});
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

QByteArray PhoneLink::subKey(const char* use, int size) const {
  QByteArray key(size, Qt::Uninitialized);
  crypto_blake2b_keyed(U8(key), static_cast<size_t>(size), U8(secret_),
                       static_cast<size_t>(secret_.size()),
                       reinterpret_cast<const uint8_t*>(use), std::strlen(use));
  return key;
}

void PhoneLink::makeKeys() {
  out_key_ = subKey("key to phone", kKeySize);
  in_key_ = subKey("key to computer", kKeySize);
  out_topic_ = "thb" + QString::fromLatin1(subKey("topic to phone", 16).toHex());
  in_topic_ =
      "thb" + QString::fromLatin1(subKey("topic to computer", 16).toHex());
}

void PhoneLink::setProblem(const QString& problem) {
  if (problem_ == problem) return;
  problem_ = problem;
  emit changed();
}

// ------------------------------------------------------------------ listening

void PhoneLink::listen() {
  stopListening();
  if (state_ == "none") return;
  const int mine = generation_;
  const QString url = relay_ + '/' + in_topic_ + "/json?since=" +
                      (since_.isEmpty() ? QStringLiteral("all") : since_);
  stream_ = RelayRequest::Send(
      url, QByteArray(),
      new RelayRequest(
          [this, mine](const QByteArray& data) {
            if (mine == generation_) heard(data);
          },
          [this, mine](int status) {
            if (mine == generation_) listenAgain(status);
          }));
  silence_.start(kSilence);
}

void PhoneLink::stopListening() {
  ++generation_;
  retry_.stop();
  silence_.stop();
  line_.clear();
  parts_.clear();  // they come again: |since_| is still in front of them
  if (stream_) stream_->Cancel();
  stream_ = nullptr;
}

void PhoneLink::listenAgain(int status) {
  stream_ = nullptr;
  silence_.stop();
  // A relay may end a connection that was fine.
  const bool fine = status == 200;
  if (!fine) {
    ++failures_;
    setProblem(status == 429 ? "limit" : "offline");
  }
  retry_.start(fine ? 1000
                    : std::min(2000 << std::min(failures_, 8),
                               status == 429 ? 5 * 60 * 1000 : 60 * 1000));
}

void PhoneLink::heard(const QByteArray& data) {
  silence_.start(kSilence);
  line_ += data;
  if (line_.size() > 1 << 20) {
    listen();
    return;
  }
  const int mine = generation_;
  for (;;) {
    const qsizetype end = line_.indexOf('\n');
    if (end < 0) return;
    const QJsonObject event =
        QJsonDocument::fromJson(line_.left(end)).object();
    line_.remove(0, end + 1);
    const QString kind = event["event"].toString();
    if (kind == "open") {
      failures_ = 0;
      if (post_failures_ == 0) setProblem(QString());
      if (post_failures_ > 0 && problem_ == "offline") postNext();
    }
    if (kind != "message") continue;
    last_seen_ = event["id"].toString();
    receive(QByteArray::fromBase64(event["message"].toString().toLatin1()));
    if (mine != generation_) return;  // it was the end of the link
    if (parts_.isEmpty()) since_ = last_seen_;
    save();
  }
}

void PhoneLink::receive(const QByteArray& body) {
  // Anybody may write to the relay. What is not from the phone stops here.
  const QByteArray plain = Open(in_key_, body);
  if (plain.size() < kIdSize + 2) return;
  const QByteArray id = plain.left(kIdSize);
  const int at = static_cast<uint8_t>(plain.at(kIdSize));
  const int count = static_cast<uint8_t>(plain.at(kIdSize + 1));
  if (known_.contains(id) || at >= count || count > kMostParts) return;
  QHash<int, QByteArray>& parts = parts_[id];
  parts.insert(at, plain.mid(kIdSize + 2));
  if (parts.size() < count) return;
  QByteArray whole;
  for (int i = 0; i < count; ++i) whole += parts.value(i);
  parts_.remove(id);
  known_.append(id);
  if (known_.size() > kKnownIds) known_.removeFirst();

  // The size of the text is in front of it.
  if (whole.size() < 4) return;
  const uint8_t* size = U8(whole);
  if (((size[0] << 24) | (size[1] << 16) | (size[2] << 8) | size[3]) >
          kMostBytes ||
      size[0]) {
    return;
  }
  const QJsonObject message =
      QJsonDocument::fromJson(qUncompress(whole)).object();
  // The relay could keep a message and hand it on again some day.
  if (Now() - static_cast<qint64>(message["at"].toDouble()) > kTooOld) return;
  handle(message, id);
}

void PhoneLink::handle(const QJsonObject& message, const QByteArray& id) {
  const QString kind = message["k"].toString();
  if (kind == "hello") {
    if (state_ == "pairing") {
      state_ = "linked";
      pairing_.stop();
      name_ = CleanFavoriteText(message["name"].toString()).left(60);
      if (name_.trimmed().isEmpty()) name_ = QStringLiteral("휴대폰");
    }
    hello();
    save();
    emit changed();
    return;
  }
  if (!linked()) return;

  if (kind == "bye") {
    forget();
    emit ended();
  } else if (kind == "ack") {
    const QByteArray of = QByteArray::fromHex(message["of"].toString().toLatin1());
    outbox_.removeIf([&of](const Outgoing& out) { return out.id == of; });
    emit changed();
  } else if (kind == "page") {
    send({{"k", "ack"}, {"of", QString::fromLatin1(id.toHex())}});
    const QString url = message["url"].toString();
    if (IsWeb(url)) {
      emit pageReceived(url, CleanFavoriteText(message["title"].toString()));
    }
  } else if (kind == "askTabs") {
    Tailnet::instance()->read([this]() { sendTabs(); });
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
    emit changed();
  } else if (kind == "favorites") {
    receiveFavorites(message);
  } else if (kind == "check" && sync_favorites_) {
    // Whether something got lost while one of the two was away for long.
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

void PhoneLink::sendTabs() {
  if (!linked()) return;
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

void PhoneLink::hello() {
  send({{"k", "hello"},
        {"name", QSysInfo::machineHostName()},
        {"favorites", sync_favorites_}});
}

// -------------------------------------------------------------------- sending

void PhoneLink::send(const QJsonObject& message, bool until_read) {
  Outgoing out;
  out.id = RandomBytes(kIdSize);
  out.message = message;
  out.until_read = until_read;
  outbox_.append(out);
  save();
  // After a failure the timer decides when to go on.
  if (post_failures_ == 0) postNext();
}

void PhoneLink::postNext() {
  if (post_ || state_ == "none") return;
  post_retry_.stop();
  if (chunks_.isEmpty()) {
    const qint64 now = Now();
    qint64 wait = 0;
    for (Outgoing& out : outbox_) {
      if (out.posted && now - out.posted < kPostAgainAfter) {
        const qint64 left = kPostAgainAfter - (now - out.posted);
        wait = wait ? std::min(wait, left) : left;
        continue;
      }
      QJsonObject message = out.message;
      message["at"] = static_cast<double>(now);
      const QByteArray whole =
          qCompress(QJsonDocument(message).toJson(QJsonDocument::Compact));
      const int count =
          static_cast<int>((whole.size() + kPartSize - 1) / kPartSize);
      if (count > kMostParts) {
        qWarning("too much for the phone: %d parts", count);
        out.posted = -1;
        continue;
      }
      for (int i = 0; i < count; ++i) {
        chunks_.append(Seal(out_key_, out.id + static_cast<char>(i) +
                                          static_cast<char>(count) +
                                          whole.mid(i * kPartSize, kPartSize))
                           .toBase64());
      }
      posting_ = out.id;
      break;
    }
    outbox_.removeIf([](const Outgoing& out) { return out.posted < 0; });
    if (chunks_.isEmpty()) {
      if (wait) post_retry_.start(static_cast<int>(wait) + 1000);
      return;
    }
  }
  const QByteArray secret = secret_;
  post_ = RelayRequest::Send(relay_ + '/' + out_topic_, chunks_.first(),
                             new RelayRequest([](const QByteArray&) {},
                                              [this, secret](int status) {
                                                // Not of a link that is over.
                                                if (secret == secret_ && post_) {
                                                  posted(status);
                                                }
                                              }));
}

void PhoneLink::posted(int status) {
  post_ = nullptr;
  if (status != 200) {
    ++post_failures_;
    setProblem(status == 429 ? "limit" : "offline");
    post_retry_.start(std::min(2000 << std::min(post_failures_, 8),
                               status == 429 ? 5 * 60 * 1000 : 60 * 1000));
    return;
  }
  post_failures_ = 0;
  if (failures_ == 0) setProblem(QString());
  chunks_.removeFirst();
  if (chunks_.isEmpty()) {
    for (Outgoing& out : outbox_) {
      if (out.id == posting_) out.posted = Now();
    }
    outbox_.removeIf(
        [](const Outgoing& out) { return out.posted && !out.until_read; });
    save();
  }
  postNext();
}

bool PhoneLink::sendPage(const QString& url, const QString& title) {
  if (!linked() || !IsWeb(url)) return false;
  send({{"k", "page"}, {"url", url}, {"title", title.left(300)}}, true);
  emit changed();
  return true;
}

bool PhoneLink::sendVault() {
  QFile file(ProfileDir() + "/thuthi-vault.json");
  if (!linked() || !file.open(QIODevice::ReadOnly)) return false;
  // Encrypted as it is on the disk. The phone needs the vault's password too.
  const QString text = QString::fromUtf8(file.readAll());
  outbox_.removeIf([](const Outgoing& out) {
    return out.message["k"].toString() == "vault" && out.posted;
  });
  send({{"k", "vault"}, {"file", text}}, true);
  emit changed();
  return true;
}

void PhoneLink::askForTabs() {
  if (linked()) send({{"k", "askTabs"}});
}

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
  outbox_.removeIf([this](const Outgoing& out) {
    return out.message["k"].toString() == "favorites" && out.id != posting_;
  });
  send({{"k", "favorites"},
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
