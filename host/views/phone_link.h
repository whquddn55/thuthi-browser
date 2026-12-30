#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QTcpServer>
#include <QTimer>

#include "favorites_merge.h"

class QTcpSocket;

// The browser on the user's phone (android/, Link.kt), over Tailscale and
// nothing else. Tailnet finds the phone and hands it a key; from then on the
// phone calls here whenever its app is in front.
//
// This is the only port the browser opens: at the Tailscale address of this
// computer, while there is a phone, and only for devices of the same account.
// A caller has to know the key before anything it says is read. The port knows
// the messages below and leads to nothing else, least of all to the control
// socket or CDP.
//
// Each line is base64(nonce 24, mac 16, XChaCha20-Poly1305 of (id 8, size 4,
// zlib(JSON {k, at, ...}))), with a key for each direction. An empty line asks
// whether the other side is still there, and is answered with one. The first
// line of the phone is hello. What must not get lost is kept until its ack, and
// sent again with the same id when the phone comes back.
//
// Logins (logins_sync.*) are never kept in a file on the way: they are sent
// again until the other side has them.
//
// Passwords are only sent as the encrypted file of the vault, and only when the
// user says so.
class PhoneLink : public QObject {
  Q_OBJECT

 public:
  static PhoneLink* instance();

  void start();
  void shutdown();

  // {state: none | linking | linked, name, connected, waiting, favorites,
  // logins, tabs}. Not the key: this goes to every page of ours.
  QJsonObject json() const;
  bool idle() const { return state_ == "none"; }
  bool linked() const { return state_ == "linked"; }

  // Starts over with a new key, and returns what the phone has to be told.
  // Empty if this computer cannot be called.
  QJsonObject begin();
  void unlink();
  void setSyncFavorites(bool on);
  void setSyncLogins(bool on);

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
  };

  PhoneLink();
  void load();
  void save();
  void forget();
  void makeKeys();

  bool listen();
  void called();
  void admit(QTcpSocket* socket);
  void hear(QTcpSocket* socket);
  bool receive(QTcpSocket* socket, const QByteArray& line);
  void handle(const QJsonObject& message);
  void hello(QTcpSocket* socket, const QJsonObject& message);

  void write(const Outgoing& out);
  void send(const QJsonObject& message);  // now or never
  void keep(const QJsonObject& message);  // until the phone has it
  void sendTabs();

  void sendSwitches();
  void sendLogins();
  void syncFavorites();
  void receiveFavorites(const QJsonObject& message);
  void rememberState(const QString& hash, const SharedFavorites& items);

  QString state_ = "none";
  QString name_;  // of the phone
  QByteArray secret_, out_key_, in_key_;

  QTcpServer server_;
  QList<QTcpSocket*> callers_;  // who has not said anything right yet
  QTcpSocket* phone_ = nullptr;
  QTimer retry_, silence_, linking_;

  QList<QByteArray> known_;  // ids of messages that were here already
  QList<Outgoing> outbox_;

  // The phone takes a state of the favorites from here if it was made from the
  // one it has. Changes on both sides come together here, never there.
  bool sync_favorites_ = true;
  int favorites_revision_ = 0;
  QTimer favorites_timer_;
  QString agreed_;  // the last state of the phone that is part of ours
  QString told_;    // the last one sent to it
  QHash<QString, QJsonArray> states_;  // by hash; what a change started from
  QStringList state_order_;

  // Off for a phone that was linked when nobody was told about it.
  bool sync_logins_ = false;
  QJsonObject logins_seen_;  // what the phone offered, {site: hash}
  QByteArray logins_id_, logins_sent_;  // of the last message, and its hash
  QByteArray logins_told_;              // the hash of what the phone has

  QJsonArray tabs_;
  bool tabs_known_ = false;
};
