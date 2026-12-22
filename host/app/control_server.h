#pragma once

#include <QObject>
#include <QLocalServer>
#include <QString>

class QLocalSocket;

// Local control API over a Unix domain socket (macOS/Linux) or a named pipe
// (Windows). No TCP port is opened. Only the current user can connect
// (QLocalServer::UserAccessOption). The line-level request format stays
// HTTP-like so `curl --unix-socket <path> http://localhost/tabs` works.
//
//   GET  /tabs
//   POST /tabs           {"url": "..."}
//   POST /tabs/activate  {"id": n}
//   POST /tabs/close     {"id": n}
//   POST /navigate       {"url": "..."}
class ControlServer : public QObject {
  Q_OBJECT

 public:
  explicit ControlServer(QObject* parent = nullptr);

  bool start(const QString& socketName);
  QString serverName() const { return server_.fullServerName(); }

 private slots:
  void onNewConnection();

 private:
  void handleRequest(QLocalSocket* socket, const QByteArray& request);

  QLocalServer server_;
};
