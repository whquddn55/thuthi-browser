#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QLocalServer>
#include <QString>
#include <QVector>

#include "include/cef_registration.h"

class BrowserTab;
class QLocalSocket;

// In-process Chrome DevTools Protocol gateway served over a Unix domain
// socket / named pipe (no TCP port). It presents the host's tabs as CDP page
// targets to Playwright (connectOverCDP with ws+unix://...) and relays raw
// protocol messages to each tab's DevTools agent. Every tab has one agent that
// all clients share; cross-origin iframes and workers are child sessions of it.
class CdpServer : public QObject {
  Q_OBJECT

 public:
  explicit CdpServer(QObject* parent = nullptr);
  ~CdpServer() override;

  bool start(const QString& socketName);
  // Drops all clients and CEF objects. Must run before CefShutdown().
  void shutdown();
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

  // One client's view of a tab, or of a child target inside it.
  struct Session {
    QString sessionId;
    int clientId = 0;
    int tabId = 0;
    QString targetId;
    QString agentSession;  // empty: the tab itself, else Agent::children key
    bool autoAttach = false;
    bool waitForDebugger = false;
  };

  struct Pending {
    int clientId = 0;
    int originalId = 0;
    QString sessionId;
    QString agentSession;
  };

  // A cross-origin iframe or worker, attached by Target.setAutoAttach.
  struct Child {
    QString parent;  // agent session it was attached from
    QJsonObject targetInfo;
  };

  struct Agent {
    int browserId = 0;
    CefRefPtr<CefRegistration> observer;
    QHash<QString, Child> children;       // agent session id -> child
    QHash<QString, int> autoAttach;       // agent session id -> AutoAttachMode
    QHash<int, Pending> pending;          // agent message id -> client request
    QJsonObject screen;     // the size a client gave the page, if it did
    QElapsedTimer resized;  // since the view got another size
  };

  enum AutoAttachMode { kOff = 0, kAttach = 1, kAttachAndWait = 2 };

  class AgentObserver;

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
  // |session| is a copy: answers can arrive, and change sessions_, meanwhile.
  void forwardSessionCommand(int id,
                             const Session session,
                             const QString& method,
                             const QJsonObject& params);
  // Sends without waiting for an answer when |pending| is null.
  bool sendToAgent(int tabId,
                   const QString& agentSession,
                   const QString& method,
                   const QJsonObject& params,
                   const Pending* pending = nullptr);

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
  void releaseTab(int tabId);
  bool hasSession(int clientId, int tabId) const;
  bool hasSessionForTab(int tabId) const;

  // Applies what the attached clients ask for to the shared agent. Returns
  // false when nothing had to change.
  bool updateAutoAttach(int tabId,
                        const QString& agentSession,
                        const Pending* pending = nullptr);
  void attachChild(const Session& parent, const QString& agentSession,
                   bool waitingForDebugger);
  // Tells clients that |agentSession| is gone, children first.
  void dropChild(int tabId, const QString& agentSession);
  void dropClientChildren(const Session& parent);
  void sendDetached(const Session& session, const QString& parentSessionId);
  void failPending(int tabId, const QString& agentSession);
  QJsonObject targetInfo(int tabId) const;
  QJsonObject browserTargetInfo() const;

  void onTabCreated(int tabId);
  void onTabClosed(int tabId);
  void onTabMetaChanged(int tabId);
  void onTabBrowserReady(int tabId);
  void onTabResized(int tabId);
  bool dropFrame(int tabId, const QJsonObject& frame);
  void onAgentMessage(int tabId, const QByteArray& message);

  void onAgentControlRequested(const QString& id, bool user);

  void removeClient(int clientId);

  QLocalServer server_;
  QHash<int, Client*> clients_;
  int nextClientId_ = 1;
  QHash<QString, Session> sessions_;
  QHash<int, Agent> agents_;                      // tabId -> DevTools agent
  int nextAgentMessageId_ = 1;
  QHash<int, QVector<QueuedCommand>> queued_;     // tabId -> queued commands
  QHash<QString, int> agentSessions_;             // id -> client driving it
  QString browserTargetId_;
  QString browserContextId_;
};
