#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QLocalServer>
#include <QString>
#include <QVector>

class QLocalSocket;

// In-process Chrome DevTools Protocol gateway served over a Unix domain
// socket / named pipe (no TCP port). It presents the host's tabs as CDP page
// targets to Playwright (connectOverCDP with ws+unix://...) and forwards
// page-level methods to each tab's CefBrowserHost::ExecuteDevToolsMethod.
class CdpServer : public QObject {
  Q_OBJECT

 public:
  explicit CdpServer(QObject* parent = nullptr);

  bool start(const QString& socketName);
  QString serverName() const { return server_.fullServerName(); }

 private slots:
  void onNewConnection();

 private:
  struct Client {
    int id = 0;
    QLocalSocket* socket = nullptr;
    QByteArray inBuf;
    QByteArray fragBuf;
    int fragOpcode = 0;
    bool handshakeDone = false;
    bool autoAttach = false;
  };

  struct Session {
    QString sessionId;
    int clientId = 0;
    int tabId = 0;
    QString targetId;
  };

  struct Pending {
    int clientId = 0;
    int originalId = 0;
    QString sessionId;
  };

  struct QueuedCommand {
    int clientId = 0;
    int originalId = 0;
    QString sessionId;
    QString method;
    QJsonObject params;
  };

  void onReadyRead(int clientId);
  void processHandshake(Client* client);
  void processFrames(int clientId, Client* client);
  void handleText(int clientId, const QByteArray& payload);
  void handleBrowserCommand(int clientId,
                            int id,
                            const QString& method,
                            const QJsonObject& params);
  void handleSessionCommand(int clientId,
                            int id,
                            const QString& sessionId,
                            const QString& method,
                            const QJsonObject& params);
  void forwardSessionCommand(int clientId,
                             int originalId,
                             const QString& sessionId,
                             int tabId,
                             const QString& method,
                             const QJsonObject& params);

  void sendJson(int clientId, const QJsonObject& obj);
  void sendFrame(Client* client, int opcode, const QByteArray& payload);
  void replyResult(int clientId,
                   int id,
                   const QString& sessionId,
                   const QJsonValue& result);
  void replyError(int clientId,
                  int id,
                  const QString& sessionId,
                  int code,
                  const QString& message);
  void sendAttached(int clientId,
                    const QString& sessionId,
                    int tabId,
                    const QString& targetId,
                    bool waitingForDebugger);

  QString createSession(int clientId, int tabId, QString* targetIdOut);
  void closeSession(const QString& sessionId);
  bool hasSessionForTab(int tabId) const;
  QJsonObject targetInfo(int tabId) const;
  QJsonObject browserTargetInfo() const;

  void onTabCreated(int tabId);
  void onTabClosed(int tabId);
  void onTabMetaChanged(int tabId);
  void onTabBrowserReady(int tabId);
  void onDevToolsResult(int tabId,
                        int messageId,
                        bool success,
                        const QByteArray& result);
  void onDevToolsEvent(int tabId,
                       const QString& method,
                       const QByteArray& params);

  void removeClient(int clientId);

  QLocalServer server_;
  QHash<int, Client*> clients_;
  int nextClientId_ = 1;
  QHash<QString, Session> sessions_;
  QHash<int, QHash<int, Pending>> pending_;       // tabId -> cefId -> pending
  QHash<int, QVector<QueuedCommand>> queued_;     // tabId -> queued commands
  QString browserTargetId_;
  QString browserContextId_;
};
