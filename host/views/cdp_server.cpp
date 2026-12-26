#include "cdp_server.h"

#include <cmath>

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLocalSocket>
#include <QSet>
#include <QSize>
#include <QUuid>

#include "browser_tab.h"
#include "all_tabs.h"
#include "browser_tabs.h"
#include "include/cef_browser.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_version.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_window.h"

namespace {

// The part of DevTools that is about one page. Everything else is refused: with
// "Target" a session of a page reaches every other page there is, the windows of
// the browser and private ones too, and with "Tethering" it opens ports.
bool IsAboutThePage(const QString& method) {
  static const QSet<QString> kDomains = {
      "Accessibility", "Animation", "Audits", "Autofill", "BackgroundService",
      "CSS", "CacheStorage", "Cast", "Console", "DOM", "DOMDebugger",
      "DOMSnapshot", "DOMStorage", "Debugger", "DeviceAccess",
      "DeviceOrientation", "Emulation", "EventBreakpoints", "FedCm", "Fetch",
      "HeadlessExperimental", "HeapProfiler", "IO", "IndexedDB", "Input",
      "Inspector", "LayerTree", "Log", "Media", "Memory", "Network", "Overlay",
      "Page", "Performance", "PerformanceTimeline", "Preload", "Profiler",
      "Runtime", "Schema", "Security", "ServiceWorker", "Storage", "Tracing",
      "WebAudio", "WebAuthn"};
  static const QSet<QString> kOthers = {
      "Browser.getVersion", "Browser.getWindowForTarget",
      "Browser.getWindowBounds", "Browser.setWindowBounds"};
  return kDomains.contains(method.section('.', 0, 0)) ||
         kOthers.contains(method);
}

// The size of a picture as it comes with a frame, empty when it is not told
// within the first bytes.
QSize PictureSize(const QString& base64) {
  const QByteArray data =
      QByteArray::fromBase64(base64.left(16384).toLatin1());
  const auto number = [&data](int at) {
    return (static_cast<uchar>(data[at]) << 8) |
           static_cast<uchar>(data[at + 1]);
  };
  if (data.startsWith("\x89PNG") && data.size() > 24) {
    return QSize(number(18), number(22));
  }
  if (!data.startsWith("\xFF\xD8")) return QSize();
  for (int at = 2; at + 9 < data.size(); at += 2 + number(at + 2)) {
    const int marker = number(at) & 0xFF;
    if (marker >= 0xC0 && marker <= 0xC3) {
      return QSize(number(at + 7), number(at + 5));
    }
  }
  return QSize();
}

QString newHexId() {
  return QUuid::createUuid().toRfc4122().toHex().toUpper();
}

}  // namespace

// Receives the raw protocol messages of one tab. Raw, because only those say
// which child session (cross-origin iframe, worker) a message belongs to.
class CdpServer::AgentObserver : public CefDevToolsMessageObserver {
 public:
  AgentObserver(CdpServer* server, int tabId)
      : server_(server), tab_id_(tabId) {}

  bool OnDevToolsMessage(CefRefPtr<CefBrowser> browser,
                         const void* message,
                         size_t message_size) override {
    server_->onAgentMessage(
        tab_id_, QByteArray(static_cast<const char*>(message),
                            static_cast<qsizetype>(message_size)));
    return true;
  }

 private:
  CdpServer* const server_;
  const int tab_id_;

  IMPLEMENT_REFCOUNTING(AgentObserver);
};

CdpServer::CdpServer(QObject* parent) : QObject(parent) {
  browserTargetId_ = newHexId();
  browserContextId_ = newHexId();

  // Private windows are not among these: scripts do not see their tabs.
  AllTabs* tabs = AllTabs::instance();
  connect(tabs, &AllTabs::tabCreated, this, &CdpServer::onTabCreated);
  connect(tabs, &AllTabs::tabClosed, this, &CdpServer::onTabClosed);
  connect(tabs, &AllTabs::tabMetaChanged, this, &CdpServer::onTabMetaChanged);
  connect(tabs, &AllTabs::tabBrowserReady, this,
          &CdpServer::onTabBrowserReady);
  // Later: the view passes its new size on to the page first.
  connect(tabs, &AllTabs::tabResized, this, &CdpServer::onTabResized,
          Qt::QueuedConnection);
  connect(tabs, &AllTabs::agentControlRequested, this,
          &CdpServer::onAgentControlRequested);
  connect(&server_, &QLocalServer::newConnection, this,
          &CdpServer::onNewConnection);
}

CdpServer::~CdpServer() {
  shutdown();
}

void CdpServer::shutdown() {
  server_.close();
  // The sockets are children of server_. Left connected, they would report
  // their end to this object while its members are already being destroyed.
  for (Client* client : std::as_const(clients_)) {
    client->socket->disconnect(this);
    client->socket->abort();
    delete client;
  }
  clients_.clear();
  sessions_.clear();
  agentSessions_.clear();
  // CEF objects have to be released before CefShutdown().
  agents_.clear();
}

bool CdpServer::start(const QString& socketName) {
  QLocalServer::removeServer(socketName);
  server_.setSocketOptions(QLocalServer::UserAccessOption);
  return server_.listen(socketName);
}

void CdpServer::onNewConnection() {
  while (QLocalSocket* socket = server_.nextPendingConnection()) {
    Client* client = new Client();
    client->id = nextClientId_++;
    client->socket = socket;
    const int clientId = client->id;
    clients_.insert(clientId, client);
    connect(socket, &QLocalSocket::readyRead, this,
            [this, clientId]() { onReadyRead(clientId); });
    connect(socket, &QLocalSocket::disconnected, this,
            [this, clientId]() { removeClient(clientId); });
  }
}

void CdpServer::onAgentControlRequested(const QString& id, bool user) {
  if (!agentSessions_.contains(id)) return;
  sendJson(agentSessions_.value(id),
           {{"method", "ThuthiBrowser.controlRequested"},
            {"params", QJsonObject{{"id", id}, {"user", user}}}});
}

void CdpServer::removeClient(int clientId) {
  Client* client = clients_.take(clientId);
  if (!client) {
    return;
  }
  QSet<int> affectedTabs;
  for (auto it = sessions_.begin(); it != sessions_.end();) {
    if (it->clientId == clientId) {
      affectedTabs.insert(it->tabId);
      it = sessions_.erase(it);
    } else {
      ++it;
    }
  }
  for (int tabId : affectedTabs) {
    releaseTab(tabId);
  }
  for (const QString& id : agentSessions_.keys(clientId)) {
    agentSessions_.remove(id);
    AllTabs::instance()->removeAgentSession(id);
  }
  if (client->socket) {
    client->socket->disconnect(this);
    client->socket->deleteLater();
  }
  delete client;
}

void CdpServer::onReadyRead(int clientId) {
  Client* client = clients_.value(clientId);
  if (!client || !client->socket) {
    return;
  }
  client->inBuf.append(client->socket->readAll());
  if (!client->handshakeDone) {
    processHandshake(client);
  }
  if (clients_.contains(clientId) && client->handshakeDone) {
    processFrames(clientId, client);
  }
}

void CdpServer::processHandshake(Client* client) {
  const int headerEnd = client->inBuf.indexOf("\r\n\r\n");
  if (headerEnd < 0) {
    return;
  }
  const QByteArray head = client->inBuf.left(headerEnd);
  client->inBuf.remove(0, headerEnd + 4);

  QByteArray key;
  for (const QByteArray& line : head.split('\n')) {
    if (line.toLower().startsWith("sec-websocket-key:")) {
      key = line.mid(18).trimmed();
      break;
    }
  }
  if (key.isEmpty()) {
    client->socket->disconnectFromServer();
    return;
  }
  const QByteArray accept =
      QCryptographicHash::hash(
          key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11",
          QCryptographicHash::Sha1)
          .toBase64();
  QByteArray response =
      "HTTP/1.1 101 Switching Protocols\r\n"
      "Upgrade: websocket\r\n"
      "Connection: Upgrade\r\n"
      "Sec-WebSocket-Accept: " +
      accept + "\r\n\r\n";
  client->socket->write(response);
  client->socket->flush();
  client->handshakeDone = true;
}

void CdpServer::processFrames(int clientId, Client* client) {
  while (clients_.contains(clientId)) {
    if (client->inBuf.size() < 2) {
      return;
    }
    const unsigned char b0 =
        static_cast<unsigned char>(client->inBuf.at(0));
    const unsigned char b1 =
        static_cast<unsigned char>(client->inBuf.at(1));
    const bool fin = (b0 & 0x80) != 0;
    const int opcode = b0 & 0x0f;
    const bool masked = (b1 & 0x80) != 0;
    quint64 len = b1 & 0x7f;
    int pos = 2;
    if (len == 126) {
      if (client->inBuf.size() < 4) {
        return;
      }
      len = (static_cast<quint64>(
                 static_cast<unsigned char>(client->inBuf.at(2)))
             << 8) |
            static_cast<unsigned char>(client->inBuf.at(3));
      pos = 4;
    } else if (len == 127) {
      if (client->inBuf.size() < 10) {
        return;
      }
      len = 0;
      for (int i = 2; i < 10; ++i) {
        len = (len << 8) |
              static_cast<unsigned char>(client->inBuf.at(i));
      }
      pos = 10;
    }
    const int maskStart = pos;
    if (masked) {
      if (client->inBuf.size() < pos + 4) {
        return;
      }
      pos += 4;
    }
    if (static_cast<quint64>(client->inBuf.size()) <
        static_cast<quint64>(pos) + len) {
      return;
    }
    QByteArray payload = client->inBuf.mid(pos, static_cast<int>(len));
    if (masked) {
      const QByteArray mask = client->inBuf.mid(maskStart, 4);
      for (int i = 0; i < payload.size(); ++i) {
        payload[i] = payload.at(i) ^ mask.at(i % 4);
      }
    }
    client->inBuf.remove(0, pos + static_cast<int>(len));

    if (opcode == 0x8) {
      sendFrame(client, 0x8, QByteArray());
      client->socket->disconnectFromServer();
      return;
    }
    if (opcode == 0x9) {
      sendFrame(client, 0xA, payload);
      continue;
    }
    if (opcode == 0xA) {
      continue;
    }
    if (opcode == 0x1 || opcode == 0x2) {
      if (fin) {
        handleText(clientId, payload);
      } else {
        client->fragOpcode = opcode;
        client->fragBuf = payload;
      }
    } else if (opcode == 0x0) {
      client->fragBuf.append(payload);
      if (fin) {
        QByteArray full = client->fragBuf;
        client->fragBuf.clear();
        handleText(clientId, full);
      }
    }
  }
}

void CdpServer::sendFrame(Client* client, int opcode, const QByteArray& payload) {
  if (!client || !client->socket) {
    return;
  }
  QByteArray frame;
  frame.append(static_cast<char>(0x80 | opcode));
  const int len = payload.size();
  if (len <= 125) {
    frame.append(static_cast<char>(len));
  } else if (len <= 65535) {
    frame.append(static_cast<char>(126));
    frame.append(static_cast<char>((len >> 8) & 0xff));
    frame.append(static_cast<char>(len & 0xff));
  } else {
    frame.append(static_cast<char>(127));
    const quint64 l = static_cast<quint64>(len);
    for (int i = 7; i >= 0; --i) {
      frame.append(static_cast<char>((l >> (8 * i)) & 0xff));
    }
  }
  frame.append(payload);
  client->socket->write(frame);
  client->socket->flush();
}

void CdpServer::sendJson(int clientId, const QJsonObject& obj) {
  Client* client = clients_.value(clientId);
  if (!client || !client->handshakeDone) {
    return;
  }
  sendFrame(client, 0x1, QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

void CdpServer::replyResult(int clientId,
                            int id,
                            const QString& sessionId,
                            const QJsonValue& result) {
  QJsonObject obj;
  obj["id"] = id;
  if (!sessionId.isEmpty()) {
    obj["sessionId"] = sessionId;
  }
  obj["result"] = result;
  sendJson(clientId, obj);
}

void CdpServer::replyError(int clientId,
                           int id,
                           const QString& sessionId,
                           int code,
                           const QString& message) {
  QJsonObject err;
  err["code"] = code;
  err["message"] = message;
  QJsonObject obj;
  obj["id"] = id;
  if (!sessionId.isEmpty()) {
    obj["sessionId"] = sessionId;
  }
  obj["error"] = err;
  sendJson(clientId, obj);
}

QJsonObject CdpServer::targetInfo(int tabId) const {
  BrowserTab* tab = AllTabs::instance()->scriptTabById(tabId);
  if (!tab) {
    return QJsonObject();
  }
  QJsonObject ti;
  ti["targetId"] = tab->targetId();
  ti["type"] = "page";
  ti["title"] = tab->title();
  ti["url"] = tab->url();
  ti["attached"] = true;
  BrowserTab* opener = AllTabs::instance()->scriptTabById(tab->openerId());
  ti["canAccessOpener"] = opener != nullptr;
  if (opener) {
    ti["openerId"] = opener->targetId();
  }
  ti["browserContextId"] = browserContextId_;
  ti["tabId"] = tabId;  // not in CDP: the id the control API uses
  return ti;
}

QJsonObject CdpServer::browserTargetInfo() const {
  QJsonObject ti;
  ti["targetId"] = browserTargetId_;
  ti["type"] = "browser";
  ti["title"] = "";
  ti["url"] = "";
  ti["attached"] = true;
  ti["canAccessOpener"] = false;
  return ti;
}

QString CdpServer::createSession(int clientId, int tabId, QString* targetIdOut) {
  for (auto it = sessions_.begin(); it != sessions_.end(); ++it) {
    if (it->clientId == clientId && it->tabId == tabId &&
        it->agentSession.isEmpty()) {
      if (targetIdOut) {
        *targetIdOut = it->targetId;
      }
      return it->sessionId;
    }
  }
  BrowserTab* tab = AllTabs::instance()->scriptTabById(tabId);
  if (!tab || tab->ofTheUser()) {
    return QString();
  }
  Session session;
  session.sessionId = newHexId();
  session.clientId = clientId;
  session.tabId = tabId;
  session.targetId = tab->targetId();
  sessions_.insert(session.sessionId, session);
  if (targetIdOut) {
    *targetIdOut = session.targetId;
  }
  tab->setAttached(true);
  // A popup has its view before its browser is reported to the tab.
  if (!tab->hasBrowser() && !tab->browserView()) {
    tab->ensureBrowser();
  }
  return session.sessionId;
}

void CdpServer::closeSession(const QString& sessionId) {
  auto it = sessions_.find(sessionId);
  if (it == sessions_.end()) {
    return;
  }
  const Session session = it.value();
  dropClientChildren(session);
  sessions_.remove(sessionId);
  releaseTab(session.tabId);
}

// After a client let go of |tabId|: what only it had asked for is undone.
void CdpServer::releaseTab(int tabId) {
  const QList<QString> attached =
      agents_.contains(tabId) ? agents_[tabId].autoAttach.keys()
                              : QList<QString>();
  for (const QString& agentSession : attached) {
    updateAutoAttach(tabId, agentSession);
  }
  if (hasSessionForTab(tabId)) {
    return;
  }
  if (agents_.value(tabId).observer) {
    // The agent outlives its clients. Left on, these would hang every request
    // and swallow every file dialog of the tab with nobody there to answer.
    sendToAgent(tabId, QString(), "Fetch.disable", QJsonObject());
    sendToAgent(tabId, QString(), "Page.setInterceptFileChooserDialog",
                QJsonObject{{"enabled", false}});
  }
  if (BrowserTab* tab = AllTabs::instance()->scriptTabById(tabId)) {
    tab->setAttached(false);
  }
}

bool CdpServer::hasSession(int clientId, int tabId) const {
  return std::any_of(sessions_.begin(), sessions_.end(),
                     [&](const Session& session) {
                       return session.clientId == clientId &&
                              session.tabId == tabId;
                     });
}

bool CdpServer::hasSessionForTab(int tabId) const {
  for (auto it = sessions_.begin(); it != sessions_.end(); ++it) {
    if (it->tabId == tabId) {
      return true;
    }
  }
  return false;
}

void CdpServer::sendAttached(int clientId,
                             const QString& sessionId,
                             int tabId,
                             const QString& targetId,
                             bool waitingForDebugger) {
  QJsonObject ti = targetInfo(tabId);
  if (ti.isEmpty()) {
    ti["targetId"] = targetId;
    ti["type"] = "page";
    ti["title"] = "";
    ti["url"] = "";
    ti["attached"] = true;
    ti["canAccessOpener"] = false;
    ti["browserContextId"] = browserContextId_;
  }
  QJsonObject params;
  params["sessionId"] = sessionId;
  params["targetInfo"] = ti;
  params["waitingForDebugger"] = waitingForDebugger;
  QJsonObject msg;
  msg["method"] = "Target.attachedToTarget";
  msg["params"] = params;
  sendJson(clientId, msg);
}

void CdpServer::handleText(int clientId, const QByteArray& payload) {
  QJsonParseError err;
  const QJsonDocument doc = QJsonDocument::fromJson(payload, &err);
  if (err.error != QJsonParseError::NoError || !doc.isObject()) {
    return;
  }
  const QJsonObject msg = doc.object();
  const QString method = msg.value("method").toString();
  const QJsonValue idVal = msg.value("id");
  const int id = idVal.isDouble() ? idVal.toInt() : -1;
  const QJsonObject params = msg.value("params").toObject();
  const QString sessionId = msg.value("sessionId").toString();
  if (method.isEmpty()) {
    return;
  }
  if (!sessionId.isEmpty()) {
    handleSessionCommand(clientId, id, sessionId, method, params);
  } else {
    handleBrowserCommand(clientId, id, method, params);
  }
}

void CdpServer::handleBrowserCommand(int clientId,
                                     int id,
                                     const QString& method,
                                     const QJsonObject& params) {
  AllTabs* tabs = AllTabs::instance();

  if (method == "Browser.getVersion") {
    const QString chromeVersion =
        QStringLiteral("%1.%2.%3.%4")
            .arg(CHROME_VERSION_MAJOR)
            .arg(CHROME_VERSION_MINOR)
            .arg(CHROME_VERSION_BUILD)
            .arg(CHROME_VERSION_PATCH);
    QJsonObject result;
    result["protocolVersion"] = "1.3";
    result["product"] = "Chrome/" + chromeVersion;
    result["revision"] = "@thuthi-browser";
    result["userAgent"] =
        "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like "
        "Gecko) Chrome/" + chromeVersion + " Safari/537.36";
    result["jsVersion"] = "15.8";
    replyResult(clientId, id, QString(), result);
    return;
  }
  if (method == "Browser.setDownloadBehavior" ||
      method == "Browser.grantPermissions" ||
      method == "Browser.resetPermissions" ||
      method == "Browser.setWindowBounds") {
    replyResult(clientId, id, QString(), QJsonObject());
    return;
  }
  if (method == "Browser.getWindowForTarget") {
    // Without a target, the window new tabs would open in.
    BrowserTab* named = tabs->tabByTargetId(params.value("targetId").toString());
    BrowserTabs* owner = named ? named->manager() : tabs->forScripts();
    BrowserTab* tab = owner ? owner->activeTab() : nullptr;
    CefRefPtr<CefWindow> window =
        tab && tab->browserView() ? tab->browserView()->GetWindow() : nullptr;
    if (!window) {
      replyError(clientId, id, QString(), -32000, "Browser window not found");
      return;
    }
    const CefRect rect = window->GetBounds();
    QJsonObject bounds;
    bounds["left"] = rect.x;
    bounds["top"] = rect.y;
    bounds["width"] = rect.width;
    bounds["height"] = rect.height;
    bounds["windowState"] = window->IsMinimized()    ? "minimized"
                            : window->IsFullscreen() ? "fullscreen"
                            : window->IsMaximized()  ? "maximized"
                                                     : "normal";
    QJsonObject result;
    result["windowId"] = owner->windowId();
    result["bounds"] = bounds;
    replyResult(clientId, id, QString(), result);
    return;
  }
  // Not in CDP. A client that drives tabs for an agent describes the agent, so
  // that the toolbar can offer the user to take over; the answer to that comes
  // as ThuthiBrowser.controlRequested. It lasts as long as the connection.
  if (method == "ThuthiBrowser.setAgentSession") {
    AgentSession session;
    session.id = params.value("id").toString();
    session.name = params.value("name").toString();
    session.color = params.value("color").toString();
    session.status = params.value("status").toString();
    session.state = params.value("state").toString("working");
    for (const QJsonValue& tab : params.value("tabIds").toArray()) {
      session.tab_ids.append(tab.toInt());
    }
    if (session.id.isEmpty()) {
      replyError(clientId, id, QString(), -32602, "id is missing");
      return;
    }
    agentSessions_.insert(session.id, clientId);
    tabs->setAgentSession(session);
    replyResult(clientId, id, QString(), QJsonObject());
    return;
  }
  if (method == "ThuthiBrowser.removeAgentSession") {
    const QString session = params.value("id").toString();
    agentSessions_.remove(session);
    tabs->removeAgentSession(session);
    replyResult(clientId, id, QString(), QJsonObject());
    return;
  }
  if (method == "Browser.close") {
    replyResult(clientId, id, QString(), QJsonObject());
    return;
  }
  if (method == "Target.setAutoAttach") {
    Client* client = clients_.value(clientId);
    const bool autoAttach = params.value("autoAttach").toBool(true);
    if (client) {
      client->autoAttach = autoAttach;
    }
    if (autoAttach) {
      for (BrowserTab* tab : tabs->scriptTabs()) {
        QString targetId;
        const QString sessionId = createSession(clientId, tab->id(), &targetId);
        if (!sessionId.isEmpty()) {
          sendAttached(clientId, sessionId, tab->id(), targetId, false);
        }
      }
    }
    replyResult(clientId, id, QString(), QJsonObject());
    return;
  }
  if (method == "Target.setDiscoverTargets") {
    replyResult(clientId, id, QString(), QJsonObject());
    return;
  }
  if (method == "Target.getTargets") {
    QJsonArray list;
    for (BrowserTab* tab : tabs->scriptTabs()) {
      if (!tab->ofTheUser()) list.append(targetInfo(tab->id()));
    }
    QJsonObject result;
    result["targetInfos"] = list;
    replyResult(clientId, id, QString(), result);
    return;
  }
  if (method == "Target.getTargetInfo") {
    QJsonObject result;
    result["targetInfo"] = browserTargetInfo();
    replyResult(clientId, id, QString(), result);
    return;
  }
  if (method == "Target.getBrowserContexts") {
    QJsonArray ids;
    ids.append(browserContextId_);
    QJsonObject result;
    result["browserContextIds"] = ids;
    replyResult(clientId, id, QString(), result);
    return;
  }
  if (method == "Target.createTarget") {
    QString url = params.value("url").toString();
    if (url.isEmpty()) {
      url = "about:blank";
    }
    if (url.trimmed().startsWith("thb:", Qt::CaseInsensitive)) {
      replyError(clientId, id, QString(), -32000,
                 "pages of the browser are for its user");
      return;
    }
    // Never disturb the tab the user is looking at: foreground only on request.
    TabOptions options;
    options.activate = !params.value("background").toBool(true);
    options.agent = true;
    options.group_id = params.value("groupId").toInt(0);  // not in CDP
    BrowserTabs* window = tabs->windowOfGroup(options.group_id);
    if (!window || window->isPrivate()) window = tabs->forAgents();
    if (!window) {
      replyError(clientId, id, QString(), -32000, "no window");
      return;
    }
    BrowserTab* tab = window->openTab(url, options);
    QJsonObject result;
    result["targetId"] = tab->targetId();
    replyResult(clientId, id, QString(), result);
    return;
  }
  if (method == "Target.closeTarget") {
    const QString targetId = params.value("targetId").toString();
    BrowserTab* tab = tabs->tabByTargetId(targetId);
    if (tab) {
      tab->manager()->closeTabById(tab->id());
    }
    QJsonObject result;
    result["success"] = true;
    replyResult(clientId, id, QString(), result);
    return;
  }
  if (method == "Target.activateTarget") {
    const QString targetId = params.value("targetId").toString();
    if (BrowserTab* tab = tabs->tabByTargetId(targetId)) {
      // A tab of an agent comes to the front of the panel, which stays closed.
      if (tab->isAside()) {
        tab->manager()->selectAside(tab->id());
      } else {
        tab->manager()->setActiveById(tab->id());
      }
    }
    replyResult(clientId, id, QString(), QJsonObject());
    return;
  }
  if (method == "Target.attachToTarget") {
    const QString targetId = params.value("targetId").toString();
    BrowserTab* tab = tabs->tabByTargetId(targetId);
    if (!tab || tab->ofTheUser()) {
      replyError(clientId, id, QString(), -32000, "target not found");
      return;
    }
    QString outTargetId;
    const QString sessionId = createSession(clientId, tab->id(), &outTargetId);
    QJsonObject result;
    result["sessionId"] = sessionId;
    replyResult(clientId, id, QString(), result);
    return;
  }
  if (method == "Target.detachFromTarget") {
    const QString sessionId = params.value("sessionId").toString();
    if (!sessionId.isEmpty()) {
      closeSession(sessionId);
    }
    replyResult(clientId, id, QString(), QJsonObject());
    return;
  }
  if (method == "Target.createBrowserContext") {
    replyError(clientId, id, QString(), -32000,
               "createBrowserContext is not supported");
    return;
  }
  if (method == "Target.disposeBrowserContext") {
    replyResult(clientId, id, QString(), QJsonObject());
    return;
  }
  replyError(clientId, id, QString(), -32601,
             QStringLiteral("'%1' wasn't found").arg(method));
}

void CdpServer::handleSessionCommand(int clientId,
                                     int id,
                                     const QString& sessionId,
                                     const QString& method,
                                     const QJsonObject& params) {
  auto it = sessions_.find(sessionId);
  if (it == sessions_.end()) {
    replyError(clientId, id, sessionId, -32001, "Session not found");
    return;
  }
  const int tabId = it->tabId;
  const bool isTab = it->agentSession.isEmpty();
  BrowserTab* tab = AllTabs::instance()->scriptTabById(tabId);
  if (!tab) {
    replyError(clientId, id, sessionId, -32000, "tab not found");
    return;
  }
  if (tab->ofTheUser()) {
    replyError(clientId, id, sessionId, -32000,
               "the tab shows a page of the browser that is for its user");
    return;
  }

  if (method == "Target.getTargetInfo") {
    QJsonObject result;
    result["targetInfo"] =
        isTab ? targetInfo(tabId)
              : agents_[tabId].children.value(it->agentSession).targetInfo;
    replyResult(clientId, id, sessionId, result);
    return;
  }
  if (isTab && (method == "Runtime.runIfWaitingForDebugger" ||
                method == "Inspector.enable")) {
    replyResult(clientId, id, sessionId, QJsonObject());
    return;
  }
  if (method == "Page.bringToFront") {
    tab->manager()->setActiveById(tabId);
    replyResult(clientId, id, sessionId, QJsonObject());
    return;
  }
  if (!tab->browser()) {
    QueuedCommand cmd;
    cmd.clientId = clientId;
    cmd.originalId = id;
    cmd.sessionId = sessionId;
    cmd.method = method;
    cmd.params = params;
    queued_[tabId].append(cmd);
    if (!tab->browserView()) {
      tab->ensureBrowser();
    }
    return;
  }
  if (method == "Target.setAutoAttach") {
    const bool wasAttaching = it->autoAttach;
    it->autoAttach = params.value("autoAttach").toBool();
    it->waitForDebugger = params.value("waitForDebuggerOnStart").toBool();
    const Session session = it.value();
    if (!session.autoAttach) {
      dropClientChildren(session);
    } else if (!wasAttaching) {
      // Children another client already caused to be attached.
      const QHash<QString, Child> children = agents_[tabId].children;
      for (auto child = children.begin(); child != children.end(); ++child) {
        if (child->parent == session.agentSession) {
          attachChild(session, child.key(), false);
        }
      }
    }
    Pending pending;
    pending.clientId = clientId;
    pending.originalId = id;
    pending.sessionId = sessionId;
    pending.agentSession = session.agentSession;
    if (!updateAutoAttach(tabId, session.agentSession, &pending)) {
      replyResult(clientId, id, sessionId, QJsonObject());
    }
    return;
  }
  if (!IsAboutThePage(method)) {
    replyError(clientId, id, sessionId, -32601,
               QStringLiteral("'%1' is not available").arg(method));
    return;
  }
  if (method == "Input.dispatchKeyEvent") {
    // With this the key would go to the browser too, whose shortcuts and menus
    // are the user's. The page does not see the difference.
    QJsonObject key = params;
    key.remove("nativeVirtualKeyCode");
    forwardSessionCommand(id, it.value(), method, key);
    return;
  }
  if (isTab && method == "Emulation.setDeviceMetricsOverride") {
    const bool sized = params.value("width").toInt() > 0 &&
                       params.value("height").toInt() > 0 &&
                       !params.value("dontSetVisibleSize").toBool();
    agents_[tabId].screen = sized ? params : QJsonObject();
  } else if (isTab && method == "Emulation.clearDeviceMetricsOverride") {
    agents_[tabId].screen = QJsonObject();
  }
  forwardSessionCommand(id, it.value(), method, params);
}

// A page that was given a size is drawn in a view of that size, until the
// window lays the view out again. The page would keep its layout, but be cut
// off: in recordings, and for clicks beyond the edge.
void CdpServer::onTabResized(int tabId) {
  if (!agents_.contains(tabId) || agents_[tabId].screen.isEmpty()) return;
  agents_[tabId].resized.start();
  sendToAgent(tabId, QString(), "Emulation.setDeviceMetricsOverride",
              agents_[tabId].screen);
}

// Frames from between the two do not belong into a recording. What a frame says
// about the page can be newer than its picture, so look at that.
bool CdpServer::dropFrame(int tabId, const QJsonObject& frame) {
  const Agent& agent = agents_[tabId];
  if (agent.screen.isEmpty() || !agent.resized.isValid() ||
      agent.resized.elapsed() > 1000) {
    return false;
  }
  const QSize picture = PictureSize(frame.value("data").toString());
  const double width = agent.screen.value("width").toDouble();
  const double height = agent.screen.value("height").toDouble();
  // It may be smaller than the page, but has its proportions.
  if (picture.isEmpty() ||
      std::abs(picture.width() * height / width - picture.height()) <= 2 ||
      std::abs(picture.height() * width / height - picture.width()) <= 2) {
    return false;
  }
  // Without this the next one does not come. Not from within this message.
  QMetaObject::invokeMethod(
      this,
      [this, tabId, id = frame.value("sessionId")]() {
        if (agents_.contains(tabId)) {
          sendToAgent(tabId, QString(), "Page.screencastFrameAck",
                      QJsonObject{{"sessionId", id}});
        }
      },
      Qt::QueuedConnection);
  return true;
}

void CdpServer::forwardSessionCommand(int id,
                                      const Session session,
                                      const QString& method,
                                      const QJsonObject& params) {
  // The agent stays enabled across our clients. Re-enabling Runtime without
  // disabling first makes it skip replaying the existing default execution
  // context, so Playwright's next connection would never learn the page's
  // main-world context id.
  if (method == "Runtime.enable") {
    sendToAgent(session.tabId, session.agentSession, "Runtime.disable",
                QJsonObject());
  }
  Pending pending;
  pending.clientId = session.clientId;
  pending.originalId = id;
  pending.sessionId = session.sessionId;
  pending.agentSession = session.agentSession;
  if (!sendToAgent(session.tabId, session.agentSession, method, params,
                   &pending)) {
    replyError(session.clientId, id, session.sessionId, -32000,
               "SendDevToolsMessage failed: " + method);
  }
}

bool CdpServer::sendToAgent(int tabId,
                            const QString& agentSession,
                            const QString& method,
                            const QJsonObject& params,
                            const Pending* pending) {
  BrowserTab* tab = AllTabs::instance()->scriptTabById(tabId);
  if (!tab || !tab->browser() || tab->ofTheUser()) {
    return false;
  }
  tab->setDriven();
  CefRefPtr<CefBrowserHost> host = tab->browser()->GetHost();
  Agent& agent = agents_[tabId];
  if (!agent.observer) {
    agent.observer =
        host->AddDevToolsMessageObserver(new AgentObserver(this, tabId));
    agent.browserId = tab->browser()->GetIdentifier();
  }
  const int messageId = nextAgentMessageId_++;
  QJsonObject message;
  message["id"] = messageId;
  message["method"] = method;
  message["params"] = params;
  if (!agentSession.isEmpty()) {
    message["sessionId"] = agentSession;
  }
  // The answer can arrive before SendDevToolsMessage returns.
  if (pending) {
    agent.pending.insert(messageId, *pending);
  }
  const QByteArray json =
      QJsonDocument(message).toJson(QJsonDocument::Compact);
  if (!host->SendDevToolsMessage(json.constData(),
                                 static_cast<size_t>(json.size()))) {
    if (agents_.contains(tabId)) {
      agents_[tabId].pending.remove(messageId);
    }
    return false;
  }
  return true;
}

bool CdpServer::updateAutoAttach(int tabId,
                                 const QString& agentSession,
                                 const Pending* pending) {
  int wanted = kOff;
  for (const Session& session : std::as_const(sessions_)) {
    if (session.tabId == tabId && session.agentSession == agentSession &&
        session.autoAttach) {
      wanted = qMax(wanted, session.waitForDebugger ? int(kAttachAndWait)
                                                    : int(kAttach));
    }
  }
  const int current = agents_[tabId].autoAttach.value(agentSession, kOff);
  if (wanted == current) {
    return false;
  }
  if (wanted == kOff) {
    agents_[tabId].autoAttach.remove(agentSession);
  } else {
    agents_[tabId].autoAttach.insert(agentSession, wanted);
  }
  if (current == kAttachAndWait) {
    // Whoever wanted them paused is gone and would never resume them.
    const QHash<QString, Child> children = agents_[tabId].children;
    for (auto it = children.begin(); it != children.end(); ++it) {
      if (it->parent == agentSession) {
        sendToAgent(tabId, it.key(), "Runtime.runIfWaitingForDebugger",
                    QJsonObject());
      }
    }
  }
  return sendToAgent(tabId, agentSession, "Target.setAutoAttach",
                     QJsonObject{{"autoAttach", wanted != kOff},
                                 {"waitForDebuggerOnStart",
                                  wanted == kAttachAndWait},
                                 {"flatten", true}},
                     pending);
}

void CdpServer::attachChild(const Session& parent,
                            const QString& agentSession,
                            bool waitingForDebugger) {
  const QJsonObject info =
      agents_[parent.tabId].children.value(agentSession).targetInfo;
  Session session;
  session.sessionId = newHexId();
  session.clientId = parent.clientId;
  session.tabId = parent.tabId;
  session.targetId = info.value("targetId").toString();
  session.agentSession = agentSession;
  sessions_.insert(session.sessionId, session);

  QJsonObject params;
  params["sessionId"] = session.sessionId;
  params["targetInfo"] = info;
  params["waitingForDebugger"] = waitingForDebugger;
  QJsonObject msg;
  msg["method"] = "Target.attachedToTarget";
  msg["params"] = params;
  msg["sessionId"] = parent.sessionId;
  sendJson(session.clientId, msg);
}

void CdpServer::dropChild(int tabId, const QString& agentSession) {
  if (!agents_.contains(tabId) ||
      !agents_[tabId].children.contains(agentSession)) {
    return;
  }
  const QHash<QString, Child> children = agents_[tabId].children;
  for (auto it = children.begin(); it != children.end(); ++it) {
    if (it->parent == agentSession) {
      dropChild(tabId, it.key());
    }
  }
  failPending(tabId, agentSession);
  const QString parent = children.value(agentSession).parent;
  agents_[tabId].children.remove(agentSession);
  agents_[tabId].autoAttach.remove(agentSession);

  QVector<Session> gone;
  QHash<int, QString> parentSessions;  // client id -> its parent session
  for (const Session& session : std::as_const(sessions_)) {
    if (session.tabId != tabId) continue;
    if (session.agentSession == agentSession) gone.append(session);
    if (session.agentSession == parent) {
      parentSessions.insert(session.clientId, session.sessionId);
    }
  }
  for (const Session& session : gone) {
    sessions_.remove(session.sessionId);
    sendDetached(session, parentSessions.value(session.clientId));
  }
}

void CdpServer::dropClientChildren(const Session& parent) {
  if (!agents_.contains(parent.tabId)) return;
  const QHash<QString, Child> children = agents_[parent.tabId].children;
  const QList<Session> sessions = sessions_.values();
  for (const Session& session : sessions) {
    if (session.clientId != parent.clientId ||
        session.tabId != parent.tabId || session.agentSession.isEmpty() ||
        children.value(session.agentSession).parent != parent.agentSession) {
      continue;
    }
    dropClientChildren(session);
    sessions_.remove(session.sessionId);
    sendDetached(session, parent.sessionId);
  }
}

void CdpServer::sendDetached(const Session& session,
                             const QString& parentSessionId) {
  QJsonObject params;
  params["sessionId"] = session.sessionId;
  params["targetId"] = session.targetId;
  QJsonObject msg;
  msg["method"] = "Target.detachedFromTarget";
  msg["params"] = params;
  if (!parentSessionId.isEmpty()) {
    msg["sessionId"] = parentSessionId;
  }
  sendJson(session.clientId, msg);
}

void CdpServer::failPending(int tabId, const QString& agentSession) {
  const QList<int> ids = agents_[tabId].pending.keys();
  for (int messageId : ids) {
    if (agents_[tabId].pending.value(messageId).agentSession != agentSession) {
      continue;
    }
    const Pending pending = agents_[tabId].pending.take(messageId);
    replyError(pending.clientId, pending.originalId, pending.sessionId, -32000,
               "Target closed");
  }
}

void CdpServer::onTabCreated(int tabId) {
  BrowserTab* tab = AllTabs::instance()->scriptTabById(tabId);
  if (!tab) {
    return;
  }
  const QList<int> clientIds = clients_.keys();
  for (int clientId : clientIds) {
    Client* client = clients_.value(clientId);
    if (!client || !client->autoAttach || hasSession(clientId, tabId)) {
      continue;
    }
    QString targetId;
    const QString sessionId = createSession(clientId, tabId, &targetId);
    if (!sessionId.isEmpty()) {
      sendAttached(clientId, sessionId, tabId, targetId, false);
    }
  }
}

void CdpServer::onTabClosed(int tabId) {
  if (agents_.contains(tabId)) {
    const QList<QString> children = agents_[tabId].children.keys();
    for (const QString& agentSession : children) {
      dropChild(tabId, agentSession);
    }
    failPending(tabId, QString());
    agents_.remove(tabId);
  }
  const QVector<QueuedCommand> queued = queued_.take(tabId);
  for (const QueuedCommand& cmd : queued) {
    replyError(cmd.clientId, cmd.originalId, cmd.sessionId, -32000,
               "Target closed");
  }
  const QList<Session> sessions = sessions_.values();
  for (const Session& session : sessions) {
    if (session.tabId == tabId) {
      sessions_.remove(session.sessionId);
      sendDetached(session, QString());
    }
  }
}

void CdpServer::onTabMetaChanged(int tabId) {
  const BrowserTab* tab = AllTabs::instance()->scriptTabById(tabId);
  if (!tab || tab->ofTheUser()) {
    return;
  }
  // For clients that were not told of the tab while it showed the settings.
  onTabCreated(tabId);
  const QJsonObject ti = targetInfo(tabId);
  QJsonObject params;
  params["targetInfo"] = ti;
  QJsonObject msg;
  msg["method"] = "Target.targetInfoChanged";
  msg["params"] = params;
  for (auto it = clients_.begin(); it != clients_.end(); ++it) {
    if (it.value()->autoAttach) {
      sendJson(it.key(), msg);
    }
  }
}

void CdpServer::onTabBrowserReady(int tabId) {
  BrowserTab* tab = AllTabs::instance()->scriptTabById(tabId);
  if (!tab || !tab->browser()) {
    return;
  }
  // A new browser comes with a new agent.
  const Agent agent = agents_.value(tabId);
  if (agent.observer &&
      agent.browserId != tab->browser()->GetIdentifier()) {
    agents_.remove(tabId);
    updateAutoAttach(tabId, QString());
  }
  const QVector<QueuedCommand> cmds = queued_.take(tabId);
  for (const QueuedCommand& cmd : cmds) {
    handleSessionCommand(cmd.clientId, cmd.originalId, cmd.sessionId,
                         cmd.method, cmd.params);
  }
}

void CdpServer::onAgentMessage(int tabId, const QByteArray& message) {
  if (!agents_.contains(tabId)) {
    return;
  }
  QJsonObject msg = QJsonDocument::fromJson(message).object();
  const QString agentSession = msg.value("sessionId").toString();

  if (msg.contains("id")) {
    Agent& agent = agents_[tabId];
    const auto it = agent.pending.constFind(msg.value("id").toInt());
    if (it == agent.pending.constEnd()) {
      return;
    }
    const Pending pending = it.value();
    agent.pending.erase(it);
    msg["id"] = pending.originalId;
    msg["sessionId"] = pending.sessionId;
    sendJson(pending.clientId, msg);
    return;
  }

  const QString method = msg.value("method").toString();
  const QJsonObject params = msg.value("params").toObject();
  if (method == "Target.attachedToTarget") {
    const QString childSession = params.value("sessionId").toString();
    Child child;
    child.parent = agentSession;
    child.targetInfo = params.value("targetInfo").toObject();
    agents_[tabId].children.insert(childSession, child);
    const QList<Session> sessions = sessions_.values();
    for (const Session& session : sessions) {
      if (session.tabId == tabId && session.agentSession == agentSession &&
          session.autoAttach) {
        attachChild(session, childSession,
                    params.value("waitingForDebugger").toBool());
      }
    }
    return;
  }
  if (method == "Target.detachedFromTarget") {
    dropChild(tabId, params.value("sessionId").toString());
    return;
  }
  if (method == "Target.targetInfoChanged") {
    const QJsonObject info = params.value("targetInfo").toObject();
    for (Child& child : agents_[tabId].children) {
      if (child.targetInfo.value("targetId") == info.value("targetId")) {
        child.targetInfo = info;
      }
    }
  }
  if (method == "Page.screencastFrame" && agentSession.isEmpty() &&
      dropFrame(tabId, params)) {
    return;
  }
  const QList<Session> sessions = sessions_.values();
  for (const Session& session : sessions) {
    if (session.tabId == tabId && session.agentSession == agentSession) {
      msg["sessionId"] = session.sessionId;
      sendJson(session.clientId, msg);
    }
  }
}
