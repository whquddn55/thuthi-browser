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
//   POST /tabs/move      {"id": n, "index": m}
//   POST /navigate       {"url": "..."}
//   GET  /groups
//   POST /groups         {"title": "...", "color": "blue", "tabIds": [1, 2]}
//   POST /groups/update  {"id": n, "title": "...", "color": "red", "collapsed": true}
//   POST /groups/close   {"id": n}          close every tab in the group
//   POST /groups/ungroup {"id": n}          move the group's tabs out, keep them open
//   POST /tabs/group     {"id": n, "groupId": m}   groupId 0 ungroups the tab
//   GET  /settings
//   POST /settings/tabs-position   {"position": "top" | "left"}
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
