#include "control_server.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>

#include "browser_tab.h"
#include "all_tabs.h"
#include "browser_tabs.h"
#include "updater.h"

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
  AllTabs* all = AllTabs::instance();
  // Private windows are out of reach here, like for the CDP server.
  const auto window_of_tab = [all](int id) -> BrowserTabs* {
    BrowserTab* tab = all->scriptTabById(id);
    return tab ? tab->manager() : nullptr;
  };
  const auto window_of_group = [all](int id) -> BrowserTabs* {
    BrowserTabs* window = all->windowOfGroup(id);
    return window && !window->isPrivate() ? window : nullptr;
  };

  if (method == "GET" && path == "/tabs") {
    QJsonArray array;
    for (BrowserTab* tab : all->scriptTabs()) {
      QJsonObject entry;
      entry["id"] = tab->id();
      entry["targetId"] = tab->targetId();
      entry["url"] = tab->url();
      entry["title"] = tab->title();
      entry["favicon"] = tab->faviconSource();
      entry["active"] = tab->isActive();
      entry["agent"] = tab->isAside();    // in the panel of the agents
      entry["inFront"] = tab->inFront();  // what the user is looking at
      entry["loading"] = tab->loading();
      entry["discarded"] = tab->discarded();
      entry["groupId"] = tab->groupId();
      entry["pinned"] = tab->pinned();
      entry["audible"] = tab->audible();
      entry["muted"] = tab->muted();
      entry["windowId"] = tab->manager()->windowId();
      array.append(entry);
    }
    reply["tabs"] = array;
  } else if (method == "GET" && path == "/windows") {
    QJsonArray array;
    for (BrowserTabs* window : all->windows()) {
      QJsonObject entry;
      entry["id"] = window->windowId();
      entry["private"] = window->isPrivate();
      entry["current"] = window == all->current();
      if (!window->isPrivate()) {
        entry["tabs"] = static_cast<int>(window->tabList().size());
      }
      array.append(entry);
    }
    reply["windows"] = array;
  } else if (method == "GET" && path == "/groups") {
    QJsonArray array;
    for (BrowserTabs* window : all->windows()) {
      if (window->isPrivate()) continue;
      for (const TabGroup& group : window->groupList()) {
        QJsonObject entry;
        entry["id"] = group.id;
        entry["title"] = group.title;
        entry["color"] = group.color;
        entry["collapsed"] = group.collapsed;
        QJsonArray tabIds;
        for (BrowserTab* tab : window->tabList()) {
          if (tab->groupId() == group.id) tabIds.append(tab->id());
        }
        entry["tabIds"] = tabIds;
        entry["windowId"] = window->windowId();
        array.append(entry);
      }
    }
    reply["groups"] = array;
  } else if (method == "POST" && path == "/groups") {
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    QVariantList tabIds;
    if (json.value("tabIds").isArray()) {
      for (const QJsonValue& v : json.value("tabIds").toArray()) {
        tabIds.append(v.toInt());
      }
    } else if (json.contains("tabId")) {
      tabIds.append(json.value("tabId").toInt());
    }
    BrowserTabs* window =
        tabIds.isEmpty() ? nullptr : window_of_tab(tabIds.first().toInt());
    if (!window) {
      window = json.value("agent").toBool() ? all->forAgents()
                                            : all->forScripts();
    }
    if (window) {
      const int id =
          window->createGroup(json.value("title").toString(),
                              json.value("color").toString(), tabIds);
      for (const QVariant& tab : std::as_const(tabIds)) {
        if (window_of_tab(tab.toInt())) all->setTabGroup(tab.toInt(), id);
      }
      reply["id"] = id;
    }
  } else if (method == "POST" && path == "/groups/update") {
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    const int id = json.value("id").toInt(-1);
    BrowserTabs* window = window_of_group(id);
    if (window && json.contains("title")) {
      window->setGroupTitle(id, json.value("title").toString());
    }
    if (window && json.contains("color")) {
      window->setGroupColor(id, json.value("color").toString());
    }
    if (window && json.contains("collapsed")) {
      window->setGroupCollapsed(id, json.value("collapsed").toBool());
    }
  } else if (method == "POST" && path == "/groups/close") {
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    const int id = json.value("id").toInt(-1);
    if (BrowserTabs* window = window_of_group(id)) window->closeGroup(id);
  } else if (method == "POST" && path == "/groups/ungroup") {
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    const int id = json.value("id").toInt(-1);
    if (BrowserTabs* window = window_of_group(id)) window->ungroupGroup(id);
  } else if (method == "POST" && path == "/tabs/group") {
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    const int id = json.value("id").toInt(-1);
    const int group = json.value("groupId").toInt(0);
    // The bridge lets go of a tab the user opened from an agent's page this
    // way. From then on it is the user's: it may ask for permissions, and is
    // kept in the session.
    BrowserTab* tab = all->scriptTabById(id);
    if (tab && group == 0) tab->setAgent(false);
    if (tab && (group == 0 || window_of_group(group))) {
      all->setTabGroup(id, group);
    }
  } else if (method == "POST" && path == "/tabs") {
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    QString url = json.value("url").toString();
    if (url.isEmpty()) {
      url = "about:blank";
    }
    // Callers of this API are scripts, so the user's tab and keyboard focus
    // stay put unless activation is requested.
    TabOptions options;
    options.activate = json.value("activate").toBool(false);
    options.group_id = json.value("groupId").toInt(0);
    BrowserTabs* window = window_of_group(options.group_id);
    if (!window) window = all->forScripts();
    if (window) {
      BrowserTab* tab = window->openTab(url, options);
      reply["index"] = window->tabList().indexOf(tab);
      reply["id"] = tab->id();
      reply["targetId"] = tab->targetId();
    }
  } else if (method == "POST" && path == "/tabs/activate") {
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    const int id = json.value("id").toInt(-1);
    if (BrowserTabs* window = window_of_tab(id)) window->present(id);
  } else if (method == "POST" && path == "/tabs/move") {
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    const int id = json.value("id").toInt(-1);
    if (BrowserTabs* window = window_of_tab(id)) {
      window->moveTabById(id, json.value("index").toInt(0));
    }
  } else if (method == "POST" && path == "/tabs/close") {
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    const int id = json.value("id").toInt(-1);
    if (BrowserTabs* window = window_of_tab(id)) window->closeTabById(id);
  } else if (method == "POST" && path == "/navigate") {
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    if (BrowserTabs* window = all->forScripts()) {
      window->navigate(json.value("url").toString());
    }
  } else if (method == "GET" && path == "/settings") {
    QJsonObject settings;
    settings["tabsPosition"] = all->tabsPosition();
    reply["settings"] = settings;
  } else if (method == "POST" && path == "/settings/tabs-position") {
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    if (!all->setTabsPosition(json.value("position").toString())) {
      reply["ok"] = false;
      reply["error"] = "position must be top or left";
    }
  } else if (method == "GET" && path == "/version") {
    reply["update"] = Updater::instance()->json();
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
