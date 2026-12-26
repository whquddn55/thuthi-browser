#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>

#include "favorites_merge.h"
#include "include/cef_urlrequest.h"

// The browser on the user's phone (android/, Link.kt).
//
// The two meet at a relay that both connect to from inside, so it works from
// anywhere and nothing here listens. The relay speaks the protocol of ntfy: it
// hands on short texts, and keeps them for some hours for who is not there. It
// sees when something is sent and how much, but not what: everything is
// encrypted with a key that only goes from this screen to the phone's camera.
//
// Passwords are only sent as the encrypted file of the vault, and only when the
// user says so.
class PhoneLink : public QObject {
  Q_OBJECT

 public:
  static PhoneLink* instance();

  void start();
  void shutdown();  // before CefShutdown()

  // {state: none | pairing | linked, name, problem, waiting, favorites, relay,
  // tabs}. Not the key: this goes to every page of ours.
  QJsonObject json() const;
  bool linked() const { return state_ == "linked"; }

  // Starts over with a new key, and returns what the phone has to be told.
  QString pair(const QString& relay);
  void unlink();
  void setSyncFavorites(bool on);

  bool sendPage(const QString& url, const QString& title);
  bool sendVault();
  // The answer comes as changed(), in json().
  void askForTabs();

 signals:
  void changed();
  // The user, here or on the phone, wants no link any more.
  void ended();
  void pageReceived(const QString& url, const QString& title);

 private:
  struct Outgoing {
    QByteArray id;
    QJsonObject message;
    qint64 posted = 0;        // when the relay took it; 0: not yet
    bool until_read = false;  // kept until the phone says that it has it
  };

  PhoneLink();
  void load();
  void save();
  void forget();
  void makeKeys();
  QByteArray subKey(const char* use, int size) const;

  void listen();
  void listenAgain(int status);
  void stopListening();
  void heard(const QByteArray& data);
  void receive(const QByteArray& body);
  void handle(const QJsonObject& message, const QByteArray& id);
  void hello();
  void sendTabs();

  void send(const QJsonObject& message, bool until_read = false);
  void postNext();
  void posted(int status);
  void setProblem(const QString& problem);

  void syncFavorites();
  void receiveFavorites(const QJsonObject& message);
  void rememberState(const QString& hash, const SharedFavorites& items);

  QString state_ = "none";
  QString relay_;
  QString name_;     // of the phone
  QString problem_;  // "", offline, limit
  QByteArray secret_;
  QByteArray out_key_, in_key_;
  QString out_topic_, in_topic_;

  CefRefPtr<CefURLRequest> stream_;
  int generation_ = 0;  // what an older request still says is not for us
  QByteArray line_;
  QString since_;      // the last message of the relay we are done with
  QString last_seen_;  // and the last one at all
  QTimer retry_, silence_, pairing_;
  int failures_ = 0;

  QHash<QByteArray, QHash<int, QByteArray>> parts_;
  QList<QByteArray> known_;  // ids of messages that were here already

  QList<Outgoing> outbox_;
  CefRefPtr<CefURLRequest> post_;
  QByteArray posting_;        // the message whose chunks these are
  QList<QByteArray> chunks_;  // still to be posted
  QTimer post_retry_;
  int post_failures_ = 0;

  // The phone takes a state of the favorites from here if it was made from the
  // one it has. Changes on both sides come together here, never there.
  bool sync_favorites_ = true;
  int favorites_revision_ = 0;
  QTimer favorites_timer_;
  QString agreed_;  // the last state of the phone that is part of ours
  QString told_;    // the last one sent to it
  QHash<QString, QJsonArray> states_;  // by hash; what a change started from
  QStringList state_order_;

  QJsonArray tabs_;
  bool tabs_known_ = false;
};
