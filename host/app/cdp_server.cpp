#include "cdp_server.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLocalSocket>
#include <QSet>
#include <QUuid>
#include <climits>
#include <cmath>

#include "browser_tab.h"
#include "browser_tabs.h"
#include "include/cef_browser.h"
#include "include/cef_values.h"
#include "include/cef_version.h"

namespace {

CefRefPtr<CefDictionaryValue> toCefDict(const QJsonObject& obj);

CefRefPtr<CefValue> toCefValue(const QJsonValue& v) {
  CefRefPtr<CefValue> cv = CefValue::Create();
  switch (v.type()) {
    case QJsonValue::Bool:
      cv->SetBool(v.toBool());
      break;
    case QJsonValue::Double: {
      const double d = v.toDouble();
      if (std::isfinite(d) && std::floor(d) == d && d >= INT_MIN &&
          d <= INT_MAX) {
        cv->SetInt(static_cast<int>(d));
      } else {
        cv->SetDouble(d);
      }
      break;
    }
    case QJsonValue::String:
      cv->SetString(CefString(v.toString().toUtf8().toStdString()));
      break;
    case QJsonValue::Array: {
      CefRefPtr<CefListValue> list = CefListValue::Create();
      const QJsonArray arr = v.toArray();
      for (int i = 0; i < arr.size(); ++i) {
        list->SetValue(i, toCefValue(arr.at(i)));
      }
      cv->SetList(list);
      break;
    }
    case QJsonValue::Object:
      cv->SetDictionary(toCefDict(v.toObject()));
      break;
    default:
      cv->SetNull();
      break;
  }
  return cv;
}

CefRefPtr<CefDictionaryValue> toCefDict(const QJsonObject& obj) {
  CefRefPtr<CefDictionaryValue> dict = CefDictionaryValue::Create();
  for (auto it = obj.begin(); it != obj.end(); ++it) {
    dict->SetValue(CefString(it.key().toUtf8().toStdString()),
                   toCefValue(it.value()));
  }
  return dict;
}

QJsonValue parseJsonBytes(const QByteArray& bytes) {
  if (bytes.trimmed().isEmpty()) {
    return QJsonObject();
  }
  QJsonParseError err;
  const QJsonDocument doc = QJsonDocument::fromJson(bytes, &err);
  if (err.error != QJsonParseError::NoError) {
    return QJsonObject();
  }
  if (doc.isObject()) {
    return doc.object();
  }
  if (doc.isArray()) {
    return doc.array();
  }
  return QJsonObject();
}

QString newHexId() {
  return QUuid::createUuid().toRfc4122().toHex().toUpper();
}

}  // namespace

CdpServer::CdpServer(QObject* parent) : QObject(parent) {
  browserTargetId_ = newHexId();
  browserContextId_ = newHexId();

  BrowserTabs* tabs = BrowserTabs::instance();
  connect(tabs, &BrowserTabs::tabCreated, this, &CdpServer::onTabCreated);
  connect(tabs, &BrowserTabs::tabClosed, this, &CdpServer::onTabClosed);
  connect(tabs, &BrowserTabs::tabMetaChanged, this,
          &CdpServer::onTabMetaChanged);
  connect(tabs, &BrowserTabs::tabBrowserReady, this,
          &CdpServer::onTabBrowserReady);
  connect(&server_, &QLocalServer::newConnection, this,
          &CdpServer::onNewConnection);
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
    if (!hasSessionForTab(tabId)) {
      if (BrowserTab* tab = BrowserTabs::instance()->tabById(tabId)) {
        tab->setPinned(false);
      }
    }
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
  BrowserTab* tab = BrowserTabs::instance()->tabById(tabId);
  if (!tab) {
    return QJsonObject();
  }
  QJsonObject ti;
  ti["targetId"] = tab->targetId();
  ti["type"] = "page";
  ti["title"] = tab->title();
  ti["url"] = tab->url();
  ti["attached"] = true;
  ti["canAccessOpener"] = false;
  ti["browserContextId"] = browserContextId_;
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
    if (it->clientId == clientId && it->tabId == tabId) {
      if (targetIdOut) {
        *targetIdOut = it->targetId;
      }
      return it->sessionId;
    }
  }
  BrowserTab* tab = BrowserTabs::instance()->tabById(tabId);
  if (!tab) {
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
  tab->setPinned(true);
  if (!tab->hasBrowser()) {
    tab->ensureBrowser();
  }
  return session.sessionId;
}

void CdpServer::closeSession(const QString& sessionId) {
  auto it = sessions_.find(sessionId);
  if (it == sessions_.end()) {
    return;
  }
  const int tabId = it->tabId;
  sessions_.erase(it);
  if (!hasSessionForTab(tabId)) {
    if (BrowserTab* tab = BrowserTabs::instance()->tabById(tabId)) {
      tab->setPinned(false);
    }
  }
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
  BrowserTabs* tabs = BrowserTabs::instance();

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
    QJsonObject bounds;
    bounds["left"] = 0;
    bounds["top"] = 0;
    bounds["width"] = 1200;
    bounds["height"] = 800;
    bounds["windowState"] = "normal";
    QJsonObject result;
    result["windowId"] = 1;
    result["bounds"] = bounds;
    replyResult(clientId, id, QString(), result);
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
      for (BrowserTab* tab : tabs->tabList()) {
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
    for (BrowserTab* tab : tabs->tabList()) {
      list.append(targetInfo(tab->id()));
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
    tabs->createTab(url);
    BrowserTab* tab = tabs->activeTab();
    if (!tab) {
      replyError(clientId, id, QString(), -32000, "failed to create tab");
      return;
    }
    QJsonObject result;
    result["targetId"] = tab->targetId();
    replyResult(clientId, id, QString(), result);
    return;
  }
  if (method == "Target.closeTarget") {
    const QString targetId = params.value("targetId").toString();
    BrowserTab* tab = tabs->tabByTargetId(targetId);
    if (tab) {
      tabs->closeTabById(tab->id());
    }
    QJsonObject result;
    result["success"] = true;
    replyResult(clientId, id, QString(), result);
    return;
  }
  if (method == "Target.activateTarget") {
    const QString targetId = params.value("targetId").toString();
    if (BrowserTab* tab = tabs->tabByTargetId(targetId)) {
      tabs->setActiveById(tab->id());
    }
    replyResult(clientId, id, QString(), QJsonObject());
    return;
  }
  if (method == "Target.attachToTarget") {
    const QString targetId = params.value("targetId").toString();
    BrowserTab* tab = tabs->tabByTargetId(targetId);
    if (!tab) {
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

  if (method == "Target.getTargetInfo") {
    QJsonObject result;
    result["targetInfo"] = targetInfo(tabId);
    replyResult(clientId, id, sessionId, result);
    return;
  }
  if (method == "Target.setAutoAttach") {
    // OOPIF auto-attach is not forwarded to CEF yet.
    replyResult(clientId, id, sessionId, QJsonObject());
    return;
  }
  if (method == "Runtime.runIfWaitingForDebugger" ||
      method == "Inspector.enable") {
    replyResult(clientId, id, sessionId, QJsonObject());
    return;
  }
  if (method == "Page.bringToFront") {
    BrowserTabs::instance()->setActiveById(tabId);
    replyResult(clientId, id, sessionId, QJsonObject());
    return;
  }
  forwardSessionCommand(clientId, id, sessionId, tabId, method, params);
}

void CdpServer::forwardSessionCommand(int clientId,
                                      int originalId,
                                      const QString& sessionId,
                                      int tabId,
                                      const QString& method,
                                      const QJsonObject& params) {
  BrowserTab* tab = BrowserTabs::instance()->tabById(tabId);
  if (!tab) {
    replyError(clientId, originalId, sessionId, -32000, "tab not found");
    return;
  }
  if (!tab->browser()) {
    QueuedCommand cmd;
    cmd.clientId = clientId;
    cmd.originalId = originalId;
    cmd.sessionId = sessionId;
    cmd.method = method;
    cmd.params = params;
    queued_[tabId].append(cmd);
    tab->ensureBrowser();
    return;
  }
  // CEF keeps the per-browser DevTools agent enabled across our sessions.
  // Re-enabling Runtime without disabling first makes CEF skip replaying the
  // existing default execution context, so Playwright's next connection
  // would never learn the page's main-world context id.
  if (method == "Runtime.enable") {
    tab->browser()->GetHost()->ExecuteDevToolsMethod(
        0, CefString("Runtime.disable"), nullptr);
  }
  CefRefPtr<CefDictionaryValue> dict;
  if (!params.isEmpty()) {
    dict = toCefDict(params);
  }
  // CEF can deliver the result synchronously from ExecuteDevToolsMethod, so the
  // pending entry has to exist before the call. Ids must increase per browser;
  // stepping by two leaves room for the auto-assigned Runtime.disable above.
  static int nextCefId = 1;
  const int cefId = (nextCefId += 2);
  Pending pending;
  pending.clientId = clientId;
  pending.originalId = originalId;
  pending.sessionId = sessionId;
  pending_[tabId].insert(cefId, pending);
  if (tab->browser()->GetHost()->ExecuteDevToolsMethod(
          cefId, CefString(method.toUtf8().toStdString()), dict) == 0) {
    pending_[tabId].remove(cefId);
    replyError(clientId, originalId, sessionId, -32000,
               "ExecuteDevToolsMethod failed: " + method);
  }
}

void CdpServer::onTabCreated(int tabId) {
  BrowserTab* tab = BrowserTabs::instance()->tabById(tabId);
  if (!tab) {
    return;
  }
  connect(tab, &BrowserTab::devToolsMethodResult, this,
          [this, tabId](int messageId, bool success, const QByteArray& result) {
            onDevToolsResult(tabId, messageId, success, result);
          });
  connect(tab, &BrowserTab::devToolsEvent, this,
          [this, tabId](const QString& method, const QByteArray& params) {
            onDevToolsEvent(tabId, method, params);
          });

  const QList<int> clientIds = clients_.keys();
  for (int clientId : clientIds) {
    Client* client = clients_.value(clientId);
    if (!client || !client->autoAttach) {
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
  QVector<Session> closing;
  for (auto it = sessions_.begin(); it != sessions_.end();) {
    if (it->tabId == tabId) {
      closing.append(it.value());
      it = sessions_.erase(it);
    } else {
      ++it;
    }
  }
  for (const Session& session : closing) {
    QJsonObject params;
    params["sessionId"] = session.sessionId;
    params["targetId"] = session.targetId;
    QJsonObject msg;
    msg["method"] = "Target.detachedFromTarget";
    msg["params"] = params;
    sendJson(session.clientId, msg);
  }
  pending_.remove(tabId);
  queued_.remove(tabId);
}

void CdpServer::onTabMetaChanged(int tabId) {
  QJsonObject ti = targetInfo(tabId);
  if (ti.isEmpty()) {
    return;
  }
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
  const QVector<QueuedCommand> cmds = queued_.take(tabId);
  for (const QueuedCommand& cmd : cmds) {
    forwardSessionCommand(cmd.clientId, cmd.originalId, cmd.sessionId, tabId,
                          cmd.method, cmd.params);
  }
}

void CdpServer::onDevToolsResult(int tabId,
                                 int messageId,
                                 bool success,
                                 const QByteArray& result) {
  auto tabIt = pending_.find(tabId);
  if (tabIt == pending_.end()) {
    return;
  }
  auto it = tabIt->find(messageId);
  if (it == tabIt->end()) {
    return;
  }
  const Pending pending = it.value();
  tabIt->erase(it);

  QJsonObject msg;
  msg["id"] = pending.originalId;
  msg["sessionId"] = pending.sessionId;
  if (success) {
    msg["result"] = parseJsonBytes(result);
  } else {
    const QJsonValue err = parseJsonBytes(result);
    if (err.isObject() && !err.toObject().isEmpty()) {
      msg["error"] = err;
    } else {
      QJsonObject fallback;
      fallback["code"] = -32000;
      fallback["message"] = "DevTools method failed";
      msg["error"] = fallback;
    }
  }
  sendJson(pending.clientId, msg);
}

void CdpServer::onDevToolsEvent(int tabId,
                                const QString& method,
                                const QByteArray& params) {
  const QJsonValue parsed = parseJsonBytes(params);
  for (auto it = sessions_.begin(); it != sessions_.end(); ++it) {
    if (it->tabId != tabId) {
      continue;
    }
    QJsonObject msg;
    msg["method"] = method;
    msg["params"] = parsed;
    msg["sessionId"] = it->sessionId;
    sendJson(it->clientId, msg);
  }
}
