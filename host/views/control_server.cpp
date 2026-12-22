#include "control_server.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>

#include "browser_tab.h"
#include "browser_tabs.h"

ControlServer::ControlServer(QObject* parent) : QObject(parent) {
  connect(&server_, &QLocalServer::newConnection, this,
          &ControlServer::onNewConnection);
}

bool ControlServer::start(const QString& socketName) {
  // Remove a stale socket file left by a previous run.
  QLocalServer::removeServer(socketName);
  server_.setSocketOptions(QLocalServer::UserAccessOption);
  return server_.listen(socketName);
}

void ControlServer::onNewConnection() {
  while (QLocalSocket* socket = server_.nextPendingConnection()) {
    socket->setProperty("buffer", QByteArray());
    connect(socket, &QLocalSocket::readyRead, this, [this, socket]() {
      QByteArray buffer = socket->property("buffer").toByteArray();
      buffer.append(socket->readAll());
      socket->setProperty("buffer", buffer);

      const int headerEnd = buffer.indexOf("\r\n\r\n");
      if (headerEnd < 0) {
        return;
      }
      int contentLength = 0;
      const QList<QByteArray> headerLines =
          buffer.left(headerEnd).split('\n');
      for (const QByteArray& line : headerLines) {
        const QByteArray lower = line.trimmed().toLower();
        if (lower.startsWith("content-length:")) {
          contentLength = lower.mid(15).trimmed().toInt();
        }
      }
      const QByteArray body = buffer.mid(headerEnd + 4);
      if (body.size() < contentLength) {
        return;
      }
      QByteArray request = buffer.left(headerEnd);
      request.append("\r\n\r\n");
      request.append(body.left(contentLength));
      handleRequest(socket, request);
    });
    connect(socket, &QLocalSocket::disconnected, socket,
            &QObject::deleteLater);
  }
}

void ControlServer::handleRequest(QLocalSocket* socket,
                                  const QByteArray& request) {
  const int headerEnd = request.indexOf("\r\n\r\n");
  const QByteArray head = request.left(headerEnd);
  const QByteArray body = request.mid(headerEnd + 4);
  const QList<QByteArray> lines = head.split('\n');
  if (lines.isEmpty()) {
    socket->disconnectFromServer();
    return;
  }
  const QList<QByteArray> requestLine = lines.first().trimmed().split(' ');
  const QByteArray method = requestLine.value(0);
  const QByteArray path = requestLine.value(1);

  QJsonObject reply;
  reply["ok"] = true;
  BrowserTabs* tabs = BrowserTabs::instance();

  if (method == "GET" && path == "/tabs") {
    QJsonArray array;
    for (BrowserTab* tab : tabs->tabList()) {
      QJsonObject entry;
      entry["id"] = tab->id();
      entry["url"] = tab->url();
      entry["title"] = tab->title();
      entry["active"] = tab->isActive();
      entry["loading"] = tab->loading();
      entry["discarded"] = tab->discarded();
      array.append(entry);
    }
    reply["tabs"] = array;
  } else if (method == "POST" && path == "/tabs") {
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    QString url = json.value("url").toString();
    if (url.isEmpty()) {
      url = "about:blank";
    }
    const int index = tabs->createTab(url);
    reply["index"] = index;
    reply["id"] = tabs->activeTabId();
  } else if (method == "POST" && path == "/tabs/activate") {
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    tabs->setActiveById(json.value("id").toInt(-1));
  } else if (method == "POST" && path == "/tabs/close") {
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    tabs->closeTabById(json.value("id").toInt(-1));
  } else if (method == "POST" && path == "/navigate") {
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    tabs->navigate(json.value("url").toString());
  } else if (method == "GET" && path == "/health") {
    reply["service"] = "thuthi-browser-control";
  } else {
    reply["ok"] = false;
    reply["error"] = "not found";
  }

  const QByteArray payload = QJsonDocument(reply).toJson(QJsonDocument::Compact);
  QByteArray response = "HTTP/1.1 200 OK\r\n";
  response += "Content-Type: application/json\r\n";
  response += "Content-Length: " + QByteArray::number(payload.size()) + "\r\n";
  response += "Connection: close\r\n\r\n";
  response += payload;
  socket->write(response);
  socket->flush();
  socket->disconnectFromServer();
}
