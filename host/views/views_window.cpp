#include "views_window.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <cmath>
#include <algorithm>

#include "browser_tab.h"
#include "browser_tabs.h"
#include "include/cef_values.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_fill_layout.h"
#include "window_util.h"

namespace {

constexpr const char* kNewTabUrl = "thb://chrome/newtab.html";
constexpr const char* kFindInPageJs = R"THB_FIND_JS(
(function () {
  'use strict';
  var HOST_ID = '__thuthi_find_box__';
  var existing = document.getElementById(HOST_ID);
  if (existing && existing.__thuthiFocus) {
    existing.__thuthiFocus();
    return;
  }
  var host = document.createElement('div');
  host.id = HOST_ID;
  host.style.cssText = 'position:fixed;top:14px;right:16px;z-index:2147483647;';
  (document.documentElement || document.body).appendChild(host);
  var shadow = host.attachShadow({ mode: 'open' });
  shadow.innerHTML = `
    <style>
      :host { all: initial; }
      .bar {
        width: 390px; max-width: calc(100vw - 32px);
        display: flex; align-items: center; gap: 4px;
        padding: 8px 8px 8px 10px;
        background: #f7f7f7;
        border: 1px solid #b9b9b9;
        border-radius: 10px;
        box-shadow: 0 6px 22px rgba(0,0,0,.24);
        font-family: "Segoe UI", "Segoe UI Variable", system-ui, -apple-system,
          "Noto Sans", "Noto Sans KR", "Noto Sans CJK KR", "Malgun Gothic", Arial, sans-serif;
        box-sizing: border-box;
      }
      input {
        flex: 1 1 auto; min-width: 0; height: 30px;
        border: 1px solid #bbb; border-radius: 6px; background: #fff;
        padding: 0 9px; outline: none; color: #222; font-size: 12.5px;
        font-family: inherit; box-sizing: border-box;
      }
      input:focus { border-color: #2169eb; box-shadow: inset 0 0 0 1px #2169eb; }
      .count { min-width: 42px; text-align: right; color: #6f6f6f; font-size: 11.5px; flex: none; padding-right: 2px; }
      button {
        width: 28px; height: 28px; border-radius: 6px; border: 0; padding: 0;
        background: transparent; color: #444; flex: none;
        display: inline-flex; align-items: center; justify-content: center;
        cursor: default; font: inherit;
      }
      button:hover { background: rgba(0,0,0,.09); }
      svg { display: block; width: 14px; height: 14px; }
    </style>
    <div class="bar">
      <input id="q" placeholder="페이지에서 찾기" spellcheck="false" autocomplete="off">
      <span class="count" id="cnt"></span>
      <button id="prev" title="이전 일치 (Shift+Enter)"><svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"><path d="M4 10l4-4 4 4"/></svg></button>
      <button id="next" title="다음 일치 (Enter)"><svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"><path d="M4 6l4 4 4-4"/></svg></button>
      <button id="close" title="닫기 (Esc)"><svg viewBox="0 0 12 12" fill="none" stroke="currentColor" stroke-width="1.25" stroke-linecap="round"><path d="M2 2l8 8M10 2l-8 8"/></svg></button>
    </div>`;
  var input = shadow.getElementById('q');
  var countEl = shadow.getElementById('cnt');
  var marks = [];
  var active = -1;

  function clearMarks() {
    for (var i = 0; i < marks.length; i++) {
      var m = marks[i];
      if (m.parentNode) m.parentNode.replaceChild(document.createTextNode(m.textContent), m);
    }
    marks = [];
    active = -1;
    try { (document.body || document.documentElement).normalize(); } catch (e) {}
  }

  function setActive(i) {
    if (!marks.length) { countEl.textContent = '0/0'; return; }
    if (active >= 0 && marks[active]) marks[active].style.backgroundColor = '#ffd54f';
    active = ((i % marks.length) + marks.length) % marks.length;
    var m = marks[active];
    if (m) {
      m.style.backgroundColor = '#ff9632';
      if (m.scrollIntoView) m.scrollIntoView({ block: 'center', inline: 'nearest' });
    }
    countEl.textContent = (active + 1) + '/' + marks.length;
  }

  function search(query) {
    clearMarks();
    if (!query) { countEl.textContent = ''; return; }
    var lower = query.toLowerCase();
    var root = document.body || document.documentElement;
    if (!root) return;
    var walker = document.createTreeWalker(root, NodeFilter.SHOW_TEXT, {
      acceptNode: function (n) {
        var p = n.parentNode;
        if (!p) return NodeFilter.FILTER_REJECT;
        var tag = p.nodeName;
        if (tag === 'SCRIPT' || tag === 'STYLE' || tag === 'NOSCRIPT' ||
            tag === 'TEXTAREA' || tag === 'OPTION' || tag === 'IFRAME') {
          return NodeFilter.FILTER_REJECT;
        }
        if (!n.nodeValue || !n.nodeValue.trim()) return NodeFilter.FILTER_REJECT;
        return NodeFilter.FILTER_ACCEPT;
      }
    });
    var nodes = [];
    var n;
    while ((n = walker.nextNode()) && nodes.length < 4000) nodes.push(n);
    for (var ni = 0; ni < nodes.length && marks.length < 500; ni++) {
      var node = nodes[ni];
      var text = node.nodeValue;
      var lowerText = text.toLowerCase();
      var pos = 0, last = 0, frag = null;
      while (marks.length < 500) {
        var idx = lowerText.indexOf(lower, pos);
        if (idx < 0) break;
        if (!frag) frag = document.createDocumentFragment();
        frag.appendChild(document.createTextNode(text.slice(last, idx)));
        var mark = document.createElement('mark');
        mark.setAttribute('data-thuthi-find', '1');
        mark.style.cssText = 'background-color:#ffd54f;color:#000;border-radius:2px;padding:0;';
        mark.textContent = text.slice(idx, idx + query.length);
        frag.appendChild(mark);
        marks.push(mark);
        last = idx + query.length;
        pos = last;
      }
      if (frag && node.parentNode) {
        frag.appendChild(document.createTextNode(text.slice(last)));
        node.parentNode.replaceChild(frag, node);
      }
    }
    if (marks.length) setActive(0); else countEl.textContent = '0/0';
  }

  function focusBox() {
    try { input.focus(); input.select(); } catch (e) {}
  }

  function close() {
    clearMarks();
    window.removeEventListener('keydown', onWinKey, true);
    if (host.parentNode) host.parentNode.removeChild(host);
  }

  function onWinKey(e) {
    if (e.key === 'F3') {
      e.preventDefault();
      if (marks.length) setActive(active + (e.shiftKey ? -1 : 1));
    } else if (e.key === 'Escape') {
      close();
    }
  }

  host.__thuthiClose = close;
  host.__thuthiFocus = focusBox;
  input.addEventListener('input', function () {
    try { search(input.value); }
    catch (err) { countEl.textContent = 'ERR'; }
  });
  input.addEventListener('keydown', function (e) {
    if (e.key === 'Enter') {
      e.preventDefault();
      if (marks.length) setActive(active + (e.shiftKey ? -1 : 1));
    } else if (e.key === 'Escape') {
      e.preventDefault();
      close();
    }
  });
  shadow.getElementById('prev').addEventListener('click', function () {
    if (marks.length) setActive(active - 1);
  });
  shadow.getElementById('next').addEventListener('click', function () {
    if (marks.length) setActive(active + 1);
  });
  shadow.getElementById('close').addEventListener('click', close);
  window.addEventListener('keydown', onWinKey, true);
  focusBox();
  setTimeout(focusBox, 60);
})()
)THB_FIND_JS";

constexpr const char* kSettingsUrl = "thb://chrome/settings.html";

bool isInternalUiUrl(const QString& url) {
  return url.startsWith("thb://chrome/") || url == "about:blank";
}

QString paramString(const QJsonObject& p, const char* key) {
  const QJsonValue v = p.value(key);
  if (v.isString()) return v.toString();
  if (v.isDouble()) return QString::number(v.toInt());
  if (v.isBool()) return v.toBool() ? "true" : "false";
  return QString();
}

int paramInt(const QJsonObject& p, const char* key, int def = -1) {
  const QJsonValue v = p.value(key);
  if (v.isDouble()) return v.toInt(def);
  if (v.isString()) {
    bool ok = false;
    const int n = v.toString().toInt(&ok);
    return ok ? n : def;
  }
  return def;
}

bool paramBool(const QJsonObject& p, const char* key) {
  const QJsonValue v = p.value(key);
  if (v.isBool()) return v.toBool();
  const QString s = paramString(p, key).trimmed().toLower();
  return s == "1" || s == "true" || s == "on" || s == "yes";
}

QJsonObject errorReply(const QString& message) {
  QJsonObject o;
  o["ok"] = false;
  o["error"] = message;
  return o;
}

class PdfPrintCallback : public CefPdfPrintCallback {
 public:
  PdfPrintCallback(BrowserTabs* manager, qint64 id, QString name, QString path)
      : manager_(manager), id_(id), name_(std::move(name)), path_(std::move(path)) {}
  void OnPdfPrintFinished(const CefString& path, bool ok) override {
    const QString done_path =
        path.ToString().empty() ? path_ : QString::fromStdString(path.ToString());
    manager_->updateDownload(id_, name_, done_path, ok ? "completed" : "canceled",
                             0, 0);
  }
  IMPLEMENT_REFCOUNTING(PdfPrintCallback);

 private:
  BrowserTabs* manager_;
  qint64 id_;
  QString name_;
  QString path_;
};

}  // namespace

ViewsWindow::ViewsWindow(QObject* parent) : QObject(parent) {
  BrowserTabs* tabs = BrowserTabs::instance();
  connect(tabs, &BrowserTabs::tabsChanged, this,
          &ViewsWindow::scheduleUpdateContent);
  connect(tabs, &BrowserTabs::activeChanged, this,
          &ViewsWindow::scheduleUpdateContent);
  connect(tabs, &BrowserTabs::tabBrowserReady, this,
          [this](int) { scheduleUpdateContent(); });
  connect(tabs, &BrowserTabs::tabsPositionChanged, this,
          &ViewsWindow::scheduleApplyLayout);
  connect(tabs, &BrowserTabs::tabMetaChanged, this, [this](int id) {
    BrowserTab* tab = BrowserTabs::instance()->tabById(id);
    if (!tab || tab->loading()) return;
    if (!isInternalUiUrl(tab->url())) {
      recordHistory(tab->url(), tab->title());
    }
  });
  connect(tabs, &BrowserTabs::tabFocused, this, [this](int) {
    QTimer::singleShot(0, this, [this]() { closeOverlay(); });
  });
  connect(tabs, &BrowserTabs::shortcut, this, [this](const QString& name) {
    BrowserTabs* t = BrowserTabs::instance();
    if (name == "newTab") {
      t->createTab(new_tab_blank_ ? "about:blank" : kNewTabUrl);
    } else if (name == "closeTab") {
      if (t->activeTab()) t->closeTab(t->activeIndex());
    } else if (name == "reload") {
      t->reload();
    } else if (name == "back") {
      t->goBack();
    } else if (name == "forward") {
      t->goForward();
    } else if (name == "find") {
      openFindInPage();
    } else if (name == "print") {
      scheduleOverlay("print", QJsonObject());
    } else if (name == "fullscreen") {
      if (window_) window_->SetFullscreen(!window_->IsFullscreen());
    } else if (name == "focusAddress") {
      if (top_ui_view_) top_ui_view_->RequestFocus();
      if (top_ui_) {
        top_ui_->ExecuteJavaScript(
            "(function(){const a=document.getElementById('address');"
            "if(a){window.focus();a.focus();a.select();}})()");
      }
    }
  });
  connect(tabs, &BrowserTabs::tabWillClose, this, [this](int id) {
    BrowserTab* tab = BrowserTabs::instance()->tabById(id);
    CefRefPtr<CefBrowserView> view = tab ? tab->browserView() : nullptr;
    if (!view || !content_) {
      return;
    }
    // Detach before CloseBrowser: destroying a browser whose CefBrowserView is
    // still attached to the CEF window tears the whole window down.
    content_->RemoveChildView(view);
    for (int i = content_views_.size() - 1; i >= 0; --i) {
      if (content_views_.at(i)->IsSame(view)) content_views_.removeAt(i);
    }
    if (shown_view_ && shown_view_->IsSame(view)) shown_view_ = nullptr;
  });
  connect(tabs, &BrowserTabs::tabWillDiscard, this, [this](int id) {
    BrowserTab* tab = BrowserTabs::instance()->tabById(id);
    if (!tab || !content_) return;
    CefRefPtr<CefBrowserView> view = tab->browserView();
    if (!view) return;
    content_->RemoveChildView(view);
    for (int i = content_views_.size() - 1; i >= 0; --i) {
      if (content_views_.at(i)->IsSame(view)) content_views_.removeAt(i);
    }
    if (shown_view_ && shown_view_->IsSame(view)) shown_view_ = nullptr;
  });
}

ViewsWindow::~ViewsWindow() {
  ClearChromeApiHandler();
  saveUiState();
}

void ViewsWindow::Create(const QStringList& initialUrls) {
  initial_urls_ = initialUrls;
  CefWindow::CreateTopLevelWindow(CefRefPtr<CefWindowDelegate>(this));
}

void ViewsWindow::OnWindowCreated(CefRefPtr<CefWindow> window) {
  window_ = window;
  loadUiState();
  SetChromeApiHandler([this](const QString& path, const QJsonObject& params) {
    return handleChromeApi(path, params);
  });
  buildUi();
  window->Show();
  window->CenterWindow(CefSize(1200, 800));
  ApplyFramelessWindow(static_cast<unsigned long>(window->GetWindowHandle()));

  QStringList urls = initial_urls_;
  if (urls.isEmpty()) {
    urls.append(kNewTabUrl);
  }
  for (const QString& url : urls) {
    BrowserTabs::instance()->createTab(url);
  }
}

void ViewsWindow::buildUi() {
  window_->SetTitle("thuthi-browser");
  window_->SetBackgroundColor(CefColorSetARGB(255, 243, 243, 243));

  // Root is always a horizontal box: [optional vertical-tabs sidebar] +
  // right column. The right column is always vertical: [chrome toolbar/top] +
  // browser content. Content is never reparented when the layout changes.
  CefBoxLayoutSettings root_settings{};
  root_settings.horizontal = 1;
  root_settings.between_child_spacing = 0;
  root_settings.inside_border_horizontal_spacing = 0;
  root_settings.inside_border_vertical_spacing = 0;
  root_layout_ = window_->SetToBoxLayout(root_settings);

  right_column_ = CefPanel::CreatePanel(nullptr);
  right_column_->SetBackgroundColor(CefColorSetARGB(255, 243, 243, 243));
  CefBoxLayoutSettings right_settings{};
  right_settings.horizontal = 0;
  right_settings.between_child_spacing = 0;
  right_settings.inside_border_horizontal_spacing = 0;
  right_settings.inside_border_vertical_spacing = 0;
  right_layout_ = right_column_->SetToBoxLayout(right_settings);

  content_ = CefPanel::CreatePanel(nullptr);
  content_->SetToFillLayout();
  content_->SetBackgroundColor(CefColorSetARGB(255, 255, 255, 255));
  right_column_->AddChildView(content_);
  right_layout_->SetFlexForView(content_, 1);

  window_->AddChildView(right_column_);
  root_layout_->SetFlexForView(right_column_, 1);

  applyLayout();
}

void ViewsWindow::scheduleApplyLayout() {
  if (apply_layout_queued_) return;
  apply_layout_queued_ = true;
  QMetaObject::invokeMethod(
      this,
      [this]() {
        apply_layout_queued_ = false;
        applyLayout();
      },
      Qt::QueuedConnection);
}

void ViewsWindow::closeChromeView(CefRefPtr<ChromeUiView>& ui,
                                  CefRefPtr<CefBrowserView>& view,
                                  CefRefPtr<CefPanel> parent) {
  if (view && parent) {
    parent->RemoveChildView(view);
  }
  if (ui) {
    ui->Close();
  }
  ui = nullptr;
  view = nullptr;
}

void ViewsWindow::applyLayout() {
  if (!window_ || !right_column_) return;
  if (overlay_controller_ || overlay_ui_) closeOverlay();
  tabs_on_left_ = BrowserTabs::instance()->tabsPosition() == "left";
  const ChromePart desired =
      tabs_on_left_ ? ChromePart::kToolbar : ChromePart::kTop;

  if (top_ui_view_ && (!has_top_part_ || top_part_ != desired)) {
    closeChromeView(top_ui_, top_ui_view_, right_column_);
    has_top_part_ = false;
  }
  if (!top_ui_view_) {
    top_ui_ = new ChromeUiView(desired);
    top_ui_view_ = top_ui_->Create();
    top_part_ = desired;
    has_top_part_ = true;
    right_column_->AddChildViewAt(top_ui_view_, 0);
    right_layout_->SetFlexForView(top_ui_view_, 0);
    right_layout_->SetFlexForView(content_, 1);
  }

  if (tabs_on_left_) {
    if (!sidebar_ui_view_) {
      sidebar_ui_ = new ChromeUiView(ChromePart::kSidebar);
      sidebar_ui_view_ = sidebar_ui_->Create();
      window_->AddChildViewAt(sidebar_ui_view_, 0);
      root_layout_->SetFlexForView(sidebar_ui_view_, 0);
    }
    root_layout_->SetFlexForView(right_column_, 1);
  } else {
    if (sidebar_ui_view_) {
      closeChromeView(sidebar_ui_, sidebar_ui_view_, window_);
    }
    root_layout_->SetFlexForView(right_column_, 1);
  }
  window_->InvalidateLayout();
}

void ViewsWindow::scheduleUpdateContent() {
  if (update_content_queued_) return;
  update_content_queued_ = true;
  QMetaObject::invokeMethod(
      this,
      [this]() {
        update_content_queued_ = false;
        updateContent();
      },
      Qt::QueuedConnection);
}

void ViewsWindow::updateContent() {
  if (!content_) return;
  BrowserTabs* tabs = BrowserTabs::instance();
  const QList<BrowserTab*>& list = tabs->tabList();

  // Keep every live tab's browser view attached and toggle visibility so a
  // closing/tab-switching background view keeps its CEF lifecycle intact.
  QList<CefRefPtr<CefView>> live;
  for (BrowserTab* tab : list) {
    CefRefPtr<CefBrowserView> view = tab->browserView();
    if (!view) continue;
    live.append(view);
    bool present = false;
    for (const CefRefPtr<CefView>& existing : content_views_) {
      if (existing->IsSame(view)) {
        present = true;
        break;
      }
    }
    if (!present) {
      content_->AddChildView(view);
      content_views_.append(view);
    }
    view->SetVisible(tab->isActive());
  }

  for (int i = content_views_.size() - 1; i >= 0; --i) {
    const CefRefPtr<CefView>& existing = content_views_.at(i);
    bool stillLive = false;
    for (const CefRefPtr<CefView>& v : live) {
      if (v->IsSame(existing)) {
        stillLive = true;
        break;
      }
    }
    if (!stillLive) {
      content_->RemoveChildView(existing);
      content_views_.removeAt(i);
    }
  }
  shown_view_ = tabs->activeTab() ? tabs->activeTab()->browserView() : nullptr;
}

namespace {

QString uiStatePath() {
  return QDir(QDir::currentPath()).filePath("profile-app/thuthi-ui.json");
}

}  // namespace

void ViewsWindow::loadUiState() {
  QFile file(uiStatePath());
  if (!file.open(QIODevice::ReadOnly)) return;
  const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
  favorites_.clear();
  for (const QJsonValue& v : root.value("favorites").toArray()) {
    const QJsonObject o = v.toObject();
    FavoriteItem item;
    item.title = o.value("title").toString();
    item.url = o.value("url").toString();
    item.favicon = o.value("favicon").toString();
    if (!item.url.isEmpty()) favorites_.append(item);
  }
  history_.clear();
  for (const QJsonValue& v : root.value("history").toArray()) {
    const QJsonObject o = v.toObject();
    HistoryItem item;
    item.title = o.value("title").toString();
    item.url = o.value("url").toString();
    item.time = static_cast<qint64>(o.value("time").toDouble());
    if (!item.url.isEmpty()) history_.append(item);
  }
  workspaces_.clear();
  next_workspace_id_ = 1;
  for (const QJsonValue& v : root.value("workspaces").toArray()) {
    const QJsonObject o = v.toObject();
    WorkspaceItem ws;
    ws.id = o.value("id").toInt();
    ws.name = o.value("name").toString();
    for (const QJsonValue& u : o.value("urls").toArray()) {
      ws.urls.append(u.toString());
    }
    if (ws.id >= 1) {
      workspaces_.append(ws);
      next_workspace_id_ = std::max(next_workspace_id_, ws.id + 1);
    }
  }
  const QJsonObject settings = root.value("settings").toObject();
  const QString engine = settings.value("searchEngine").toString();
  if (engine == "bing" || engine == "google" || engine == "naver") {
    search_engine_ = engine;
  }
  new_tab_blank_ = settings.value("newTabBlank").toBool(false);
}

void ViewsWindow::saveUiState() {
  QDir().mkpath("profile-app");
  QJsonObject root;
  QJsonArray favs;
  for (const FavoriteItem& f : favorites_) {
    QJsonObject o;
    o["title"] = f.title;
    o["url"] = f.url;
    o["favicon"] = f.favicon;
    favs.append(o);
  }
  root["favorites"] = favs;
  QJsonArray hist;
  for (const HistoryItem& h : history_) {
    QJsonObject o;
    o["title"] = h.title;
    o["url"] = h.url;
    o["time"] = static_cast<double>(h.time);
    hist.append(o);
  }
  root["history"] = hist;
  QJsonArray wss;
  for (const WorkspaceItem& ws : workspaces_) {
    QJsonObject o;
    o["id"] = ws.id;
    o["name"] = ws.name;
    QJsonArray urls;
    for (const QString& u : ws.urls) urls.append(u);
    o["urls"] = urls;
    wss.append(o);
  }
  root["workspaces"] = wss;
  QJsonObject settings;
  settings["searchEngine"] = search_engine_;
  settings["newTabBlank"] = new_tab_blank_;
  root["settings"] = settings;

  QSaveFile file(uiStatePath());
  if (!file.open(QIODevice::WriteOnly)) return;
  file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
  file.commit();
}

void ViewsWindow::recordHistory(const QString& url, const QString& title) {
  if (url.isEmpty() || isInternalUiUrl(url)) return;
  QString t = title.trimmed();
  if (t.isEmpty()) t = url;
  if (!history_.isEmpty() && history_.first().url == url) {
    if (history_.first().title != t) {
      history_.first().title = t;
      saveUiState();
    }
    return;
  }
  HistoryItem item;
  item.url = url;
  item.title = t;
  item.time = QDateTime::currentMSecsSinceEpoch();
  history_.prepend(item);
  while (history_.size() > 300) history_.removeLast();
  saveUiState();
}

void ViewsWindow::toggleFavoriteForUrl(const QString& url, const QString& title,
                                       const QString& favicon) {
  if (url.isEmpty() || url == "about:blank" || url.startsWith("thb://chrome/newtab")) {
    return;
  }
  for (int i = 0; i < favorites_.size(); ++i) {
    if (favorites_.at(i).url == url) {
      favorites_.removeAt(i);
      saveUiState();
      return;
    }
  }
  FavoriteItem item;
  item.url = url;
  item.title = title.trimmed().isEmpty() ? url : title.trimmed();
  item.favicon = favicon;
  favorites_.prepend(item);
  saveUiState();
}

void ViewsWindow::removeFavorite(const QString& url) {
  for (int i = favorites_.size() - 1; i >= 0; --i) {
    if (favorites_.at(i).url == url) {
      favorites_.removeAt(i);
      saveUiState();
      return;
    }
  }
}

void ViewsWindow::scheduleOverlay(const QString& type, const QJsonObject& params) {
  const QJsonObject copy = params;
  QTimer::singleShot(25, this, [this, type, copy]() {
    showOverlay(type, copy);
  });
}

void ViewsWindow::showOverlay(const QString& type, const QJsonObject& params) {
  if (!window_) return;
  closeOverlay();

  QString url = QStringLiteral("thb://chrome/popup.html?type=") +
                QString::fromLatin1(QUrl::toPercentEncoding(type));
  const int tab_id = paramInt(params, "tabId", -1);
  if (tab_id >= 0) url += QStringLiteral("&tabId=%1").arg(tab_id);
  const int group_id = paramInt(params, "groupId", -1);
  if (group_id >= 0) url += QStringLiteral("&groupId=%1").arg(group_id);

  int w = 340;
  int h = 420;
  if (type == "find") { w = 390; h = 56; }
  else if (type == "print") { w = 360; h = 240; }
  else if (type == "top" || type == "main") { w = 340; h = 440; }
  else if (type == "tab") { w = 256; h = 336; }
  else if (type == "group") { w = 288; h = 368; }
  else if (type == "favorites") { w = 380; h = 460; }
  else if (type == "history") { w = 380; h = 500; }
  else if (type == "workspaces") { w = 380; h = 420; }
  else if (type == "downloads") { w = 380; h = 340; }
  else if (type == "extensions") { w = 380; h = 280; }
  else if (type == "pageinfo") { w = 380; h = 300; }

  const CefSize win = window_->GetSize();
  int default_y = 44;
  if (type == "find") default_y = tabs_on_left_ ? 54 : 94;
  else if (type == "print") default_y = 62;
  const int default_x = win.width - w - (type == "find" ? 16 : 12);
  int x = params.contains("x") ? paramInt(params, "x", default_x) : default_x;
  int y = params.contains("y") ? paramInt(params, "y", default_y) : default_y;
  x = std::max(6, std::min(x, std::max(6, win.width - w - 6)));
  y = std::max(6, std::min(y, std::max(6, win.height - h - 6)));

  overlay_type_ = type;
  overlay_ui_ = new ChromeUiView(ChromePart::kTop, url);
  overlay_view_ = overlay_ui_->Create();
  overlay_view_->SetFocusable(true);
  overlay_controller_ = window_->AddOverlayView(
      overlay_view_, CEF_DOCKING_MODE_CUSTOM, true);
  if (!overlay_controller_) {
    overlay_ui_->Close();
    overlay_ui_ = nullptr;
    overlay_view_ = nullptr;
    overlay_type_.clear();
    return;
  }
  overlay_controller_->SetBounds(CefRect(x, y, w, h));
  overlay_controller_->SetVisible(true);
  if (window_) window_->Activate();
  if (overlay_view_) overlay_view_->RequestFocus();
  QTimer::singleShot(40, this, [this, type]() {
    if (overlay_view_) overlay_view_->RequestFocus();
    if (overlay_ui_) {
      overlay_ui_->FocusBrowser();
      if (type == "find") {
        overlay_ui_->ExecuteJavaScript(
            "(function(){const i=document.getElementById('findInput');"
            "if(i&&document.activeElement!==i){i.focus();i.select();}})()");
      }
    }
  });
  QTimer::singleShot(180, this, [this, type]() {
    if (!overlay_controller_ || !overlay_view_) return;
    overlay_view_->RequestFocus();
    if (overlay_ui_) overlay_ui_->FocusBrowser();
  });
  QTimer::singleShot(360, this, [this, type]() {
    if (!overlay_controller_ || !overlay_view_ || !overlay_ui_) return;
    if (type == "find") {
      overlay_ui_->ExecuteJavaScript(
          "(function(){const i=document.getElementById('findInput');"
          "if(i&&document.activeElement!==i){i.focus();}})()");
    }
  });
}

void ViewsWindow::closeOverlay() {
  if (overlay_type_ == "find") {
    BrowserTabs::instance()->stopFind();
  }
  CefRefPtr<CefOverlayController> controller = overlay_controller_;
  overlay_controller_ = nullptr;
  if (controller) {
    controller->SetVisible(false);
    controller->Destroy();
  }
  CefRefPtr<ChromeUiView> ui = overlay_ui_;
  overlay_ui_ = nullptr;
  if (ui) ui->Close();
  overlay_view_ = nullptr;
  overlay_type_.clear();
}

QJsonObject ViewsWindow::stateJson() const {
  BrowserTabs* tabs = BrowserTabs::instance();
  BrowserTab* active = tabs->activeTab();
  const QString active_url = active ? active->url() : QString();
  bool bookmarked = false;
  for (const FavoriteItem& f : favorites_) {
    if (f.url == active_url) {
      bookmarked = true;
      break;
    }
  }

  QJsonArray tab_array;
  for (BrowserTab* tab : tabs->tabList()) {
    QJsonObject t;
    QString title = tab->title();
    if (title.isEmpty()) {
      title = tab->url() == kNewTabUrl ? "새 탭" : tab->url();
      if (title.isEmpty()) title = "새 탭";
    }
    t["id"] = tab->id();
    t["title"] = title;
    t["url"] = tab->url();
    t["favicon"] = tab->faviconUrl();
    t["active"] = tab->isActive();
    t["loading"] = tab->loading();
    t["discarded"] = tab->discarded();
    t["groupId"] = tab->groupId();
    tab_array.append(t);
  }
  QJsonArray group_array;
  for (const TabGroup& group : tabs->groupList()) {
    QJsonObject g;
    g["id"] = group.id;
    g["title"] = group.title;
    g["color"] = group.color;
    g["collapsed"] = group.collapsed;
    group_array.append(g);
  }
  QJsonArray fav_array;
  for (const FavoriteItem& f : favorites_) {
    QJsonObject o;
    o["title"] = f.title;
    o["url"] = f.url;
    o["favicon"] = f.favicon;
    fav_array.append(o);
  }
  QJsonArray hist_array;
  for (const HistoryItem& h : history_) {
    QJsonObject o;
    o["title"] = h.title;
    o["url"] = h.url;
    o["time"] = static_cast<double>(h.time);
    hist_array.append(o);
  }
  QJsonArray ws_array;
  for (const WorkspaceItem& ws : workspaces_) {
    QJsonObject o;
    o["id"] = ws.id;
    o["name"] = ws.name;
    QJsonArray urls;
    for (const QString& u : ws.urls) urls.append(u);
    o["urls"] = urls;
    ws_array.append(o);
  }
  QJsonArray dl_array;
  for (const DownloadEntry& d : tabs->downloadList()) {
    QJsonObject o;
    o["id"] = static_cast<double>(d.id);
    o["name"] = d.name;
    o["path"] = d.path;
    o["state"] = d.state;
    o["received"] = static_cast<double>(d.received);
    o["total"] = static_cast<double>(d.total);
    dl_array.append(o);
  }
  const double zoom_level = tabs->activeZoomLevel();
  const int zoom_percent =
      std::max(25, std::min(500, static_cast<int>(std::lround(std::pow(1.2, zoom_level) * 100.0))));

  QJsonObject window_obj;
  window_obj["maximized"] = window_ ? window_->IsMaximized() : false;
  window_obj["fullscreen"] = window_ ? window_->IsFullscreen() : false;

  QJsonObject settings;
  settings["searchEngine"] = search_engine_;
  settings["newTabBlank"] = new_tab_blank_;

  QJsonObject state;
  state["ok"] = true;
  state["tabs"] = tab_array;
  state["groups"] = group_array;
  state["activeId"] = tabs->activeTabId();
  state["layout"] = tabs->tabsPosition();
  state["canGoBack"] = tabs->canGoBack();
  state["canGoForward"] = tabs->canGoForward();
  state["loading"] = tabs->activeLoading();
  state["window"] = window_obj;
  state["favorites"] = fav_array;
  state["history"] = hist_array;
  state["workspaces"] = ws_array;
  state["downloads"] = dl_array;
  state["settings"] = settings;
  state["bookmarked"] = bookmarked;
  state["zoomPercent"] = zoom_percent;
  state["overlayOpen"] = overlay_controller_ != nullptr;
  QJsonObject find_obj;
  find_obj["text"] = tabs->findText();
  find_obj["count"] = tabs->findCount();
  find_obj["ordinal"] = tabs->findOrdinal();
  state["find"] = find_obj;
  return state;
}

QJsonObject ViewsWindow::handleChromeAction(const QJsonObject& params) {
  const QString op = paramString(params, "op");
  BrowserTabs* tabs = BrowserTabs::instance();
  QJsonObject reply;
  reply["ok"] = true;

  if (op == "activate") {
    tabs->setActiveById(paramInt(params, "id"));
  } else if (op == "close") {
    tabs->closeTabById(paramInt(params, "id"));
  } else if (op == "moveTab") {
    tabs->moveTabById(paramInt(params, "id"), paramInt(params, "index", 0));
  } else if (op == "newTab") {
    QString url = paramString(params, "url");
    if (url.isEmpty()) url = new_tab_blank_ ? "about:blank" : kNewTabUrl;
    tabs->createTab(url);
    reply["id"] = tabs->activeTabId();
  } else if (op == "navigate") {
    QString raw = paramString(params, "url").trimmed();
    if (raw.isEmpty()) return errorReply("empty url");
    QString target = raw;
    if (!target.contains("://") && !target.startsWith("about:") &&
        !target.startsWith("thb:")) {
      const bool looks_like_host =
          target.contains('.') && !target.contains(' ');
      if (looks_like_host) {
        target = "https://" + target;
      } else {
        const QString encoded =
            QString::fromLatin1(QUrl::toPercentEncoding(target));
        if (search_engine_ == "google") {
          target = "https://www.google.com/search?q=" + encoded;
        } else if (search_engine_ == "naver") {
          target = "https://search.naver.com/search.naver?query=" + encoded;
        } else {
          target = "https://www.bing.com/search?q=" + encoded;
        }
      }
    }
    tabs->navigate(target);
  } else if (op == "back") {
    tabs->goBack();
  } else if (op == "forward") {
    tabs->goForward();
  } else if (op == "reload") {
    tabs->reload();
  } else if (op == "stop") {
    tabs->stop();
  } else if (op == "setLayout") {
    const QString layout = paramString(params, "layout").toLower();
    if (!tabs->setTabsPosition(layout)) return errorReply("layout must be top or left");
  } else if (op == "toggleLayout") {
    tabs->setTabsPosition(tabs->tabsPosition() == "left" ? "top" : "left");
  } else if (op == "groupCreate") {
    int tab_id = paramInt(params, "tabId", -1);
    if (tab_id < 0 && tabs->activeTab()) tab_id = tabs->activeTab()->id();
    QVariantList ids;
    if (tab_id > 0) ids.append(tab_id);
    const int gid = tabs->createGroup(paramString(params, "title"),
                                      paramString(params, "color"), ids);
    reply["groupId"] = gid;
  } else if (op == "groupUngroup") {
    const int gid = paramInt(params, "groupId");
    const int tab_id = paramInt(params, "tabId");
    if (gid > 0) {
      tabs->ungroupGroup(gid);
    } else if (tab_id > 0) {
      tabs->setTabGroup(tab_id, 0);
    } else if (BrowserTab* active = tabs->activeTab()) {
      if (active->groupId() != 0) tabs->setTabGroup(active->id(), 0);
    }
  } else if (op == "groupClose") {
    tabs->closeGroup(paramInt(params, "groupId"));
  } else if (op == "groupCollapse") {
    tabs->setGroupCollapsed(paramInt(params, "groupId"),
                            paramBool(params, "collapsed"));
  } else if (op == "groupUpdate") {
    const int gid = paramInt(params, "groupId");
    if (params.contains("title")) {
      tabs->setGroupTitle(gid, paramString(params, "title"));
    }
    if (params.contains("color")) {
      tabs->setGroupColor(gid, paramString(params, "color"));
    }
  } else if (op == "setTabGroup") {
    tabs->setTabGroup(paramInt(params, "tabId"), paramInt(params, "groupId", 0));
  } else if (op == "openFind") {
    openFindInPage();
  } else if (op == "find") {
    const bool forward =
        params.contains("forward") ? paramBool(params, "forward") : true;
    tabs->startFind(paramString(params, "text"), forward,
                    paramBool(params, "matchCase"));
  } else if (op == "findNext") {
    const bool forward =
        params.contains("forward") ? paramBool(params, "forward") : true;
    tabs->findNext(forward);
  } else if (op == "findReady") {
    if (overlay_type_ == "find" && overlay_ui_) {
      overlay_ui_->FocusBrowser();
      overlay_ui_->ClickAt(90, 24);
    }
  } else if (op == "findClose") {
    tabs->stopFind();
  } else if (op == "printPdf") {
    BrowserTab* tab = tabs->activeTab();
    CefRefPtr<CefBrowser> browser = tab ? tab->browser() : nullptr;
    if (!browser) return errorReply("인쇄할 페이지가 없습니다");
    QString raw = tab->title().trimmed();
    if (raw.isEmpty()) raw = QUrl(tab->url()).host();
    if (raw.isEmpty()) raw = "page";
    QString safe;
    for (const QChar c : raw) {
      if (c.isLetterOrNumber() || c == ' ' || c == '-' || c == '_') {
        safe.append(c);
      } else {
        safe.append('_');
      }
    }
    safe = safe.trimmed();
    while (safe.contains("  ")) safe.replace("  ", " ");
    if (safe.isEmpty()) safe = "page";
    if (safe.size() > 80) safe = safe.left(80);
    const QString dir_path = QDir::homePath() + "/Downloads";
    QDir().mkpath(dir_path);
    QString candidate = QDir(dir_path).filePath(safe + ".pdf");
    int n = 1;
    while (QFileInfo::exists(candidate)) {
      candidate = QDir(dir_path).filePath(
          QStringLiteral("%1 (%2).pdf").arg(safe).arg(n++));
    }
    static qint64 next_pdf_id = -1;
    const qint64 id = next_pdf_id--;
    const QString file_name = QFileInfo(candidate).fileName();
    tabs->updateDownload(id, file_name, candidate, "in_progress", 0, 0);
    CefPdfPrintSettings settings;
    settings.print_background = true;
    browser->GetHost()->PrintToPDF(
        candidate.toStdString(), settings,
        new PdfPrintCallback(tabs, id, file_name, candidate));
    reply["path"] = candidate;
  } else if (op == "openSettings") {
    tabs->createTab(kSettingsUrl);
    reply["id"] = tabs->activeTabId();
  } else if (op == "openOverlay") {
    scheduleOverlay(paramString(params, "type"), params);
  } else if (op == "resizeOverlay") {
    if (overlay_controller_ && window_) {
      const CefRect b = overlay_controller_->GetBounds();
      const CefSize win = window_->GetSize();
      int h = paramInt(params, "height", b.height);
      h = std::max(80, std::min(h, std::max(80, win.height - b.y - 6)));
      if (h != b.height) {
        overlay_controller_->SetBounds(CefRect(b.x, b.y, b.width, h));
      }
    }
  } else if (op == "closeOverlay") {
    QTimer::singleShot(20, this, [this]() { closeOverlay(); });
  } else if (op == "toggleFavorite") {
    BrowserTab* tab = tabs->activeTab();
    if (tab) {
      toggleFavoriteForUrl(tab->url(), tab->title(), tab->faviconUrl());
      reply["bookmarked"] = [&]() {
        for (const FavoriteItem& f : favorites_) {
          if (f.url == tab->url()) return true;
        }
        return false;
      }();
    }
  } else if (op == "removeFavorite") {
    removeFavorite(paramString(params, "url"));
  } else if (op == "clearHistory") {
    history_.clear();
    saveUiState();
  } else if (op == "removeHistory") {
    const QString url = paramString(params, "url");
    const qint64 when = paramString(params, "time").toLongLong();
    for (int i = history_.size() - 1; i >= 0; --i) {
      if (history_.at(i).url == url &&
          (when == 0 || history_.at(i).time == when)) {
        history_.removeAt(i);
        break;
      }
    }
    saveUiState();
  } else if (op == "saveWorkspace") {
    WorkspaceItem ws;
    ws.id = next_workspace_id_++;
    ws.name = paramString(params, "name").trimmed();
    if (ws.name.isEmpty()) ws.name = QStringLiteral("작업 공간 %1").arg(ws.id);
    for (BrowserTab* tab : tabs->tabList()) {
      if (!tab->url().isEmpty() && !isInternalUiUrl(tab->url())) {
        ws.urls.append(tab->url());
      }
    }
    if (ws.urls.isEmpty()) return errorReply("저장할 탭이 없습니다");
    workspaces_.append(ws);
    saveUiState();
    reply["id"] = ws.id;
  } else if (op == "openWorkspace") {
    const int id = paramInt(params, "id");
    for (const WorkspaceItem& ws : workspaces_) {
      if (ws.id != id) continue;
      QVariantList ids;
      for (const QString& url : ws.urls) {
        tabs->createTab(url);
        if (tabs->activeTab()) ids.append(tabs->activeTab()->id());
      }
      if (!ids.isEmpty()) {
        reply["groupId"] = tabs->createGroup(ws.name, "", ids);
      }
      break;
    }
  } else if (op == "removeWorkspace") {
    const int id = paramInt(params, "id");
    for (int i = workspaces_.size() - 1; i >= 0; --i) {
      if (workspaces_.at(i).id == id) workspaces_.removeAt(i);
    }
    saveUiState();
  } else if (op == "setSetting") {
    const QString key = paramString(params, "key");
    const QString value = paramString(params, "value");
    if (key == "searchEngine") {
      if (value != "bing" && value != "google" && value != "naver") {
        return errorReply("invalid search engine");
      }
      search_engine_ = value;
      saveUiState();
    } else if (key == "newTabBlank") {
      new_tab_blank_ = paramBool(params, "value");
      saveUiState();
    } else {
      return errorReply("unknown setting");
    }
  } else if (op == "zoomIn") {
    tabs->setActiveZoomLevel(std::min(6.0, tabs->activeZoomLevel() + 0.5));
  } else if (op == "zoomOut") {
    tabs->setActiveZoomLevel(std::max(-4.0, tabs->activeZoomLevel() - 0.5));
  } else if (op == "zoomReset") {
    tabs->setActiveZoomLevel(0.0);
  } else if (op == "toggleFullscreen") {
    if (window_) window_->SetFullscreen(!window_->IsFullscreen());
  } else if (op == "windowMinimize") {
    if (window_) window_->Minimize();
  } else if (op == "windowMaximize") {
    if (window_) {
      if (window_->IsMaximized()) {
        window_->Restore();
      } else {
        window_->Maximize();
      }
    }
  } else if (op == "windowMoveBy") {
    if (window_) {
      MoveNativeWindowBy(static_cast<unsigned long>(window_->GetWindowHandle()),
                         paramInt(params, "dx", 0),
                         paramInt(params, "dy", 0));
    }
  } else if (op == "windowClose") {
    if (window_) window_->Close();
  } else {
    return errorReply("unknown action: " + op);
  }
  return reply;
}

void ViewsWindow::openFindInPage() {
  BrowserTab* tab = BrowserTabs::instance()->activeTab();
  if (!tab || !tab->browser()) return;
  if (tab->browserView()) tab->browserView()->RequestFocus();
  tab->browser()->GetHost()->SetFocus(true);
  CefRefPtr<CefFrame> frame = tab->browser()->GetMainFrame();
  if (!frame) return;
  frame->ExecuteJavaScript(kFindInPageJs, frame->GetURL(), 0);
  const int tab_id = tab->id();
  QTimer::singleShot(90, this, [this, tab_id]() {
    BrowserTab* t = BrowserTabs::instance()->tabById(tab_id);
    if (!t || !t->browser()) return;
    if (t->browserView()) t->browserView()->RequestFocus();
    t->browser()->GetHost()->SetFocus(true);
    CefRefPtr<CefFrame> f = t->browser()->GetMainFrame();
    if (f) f->ExecuteJavaScript(kFindInPageJs, f->GetURL(), 0);
  });
}

QJsonObject ViewsWindow::handleChromeApi(const QString& path,
                                         const QJsonObject& params) {
  if (path == "/api/state") {
    return stateJson();
  }
  if (path == "/api/action") {
    return handleChromeAction(params);
  }
  return errorReply("unknown api");
}

void ViewsWindow::OnWindowDestroyed(CefRefPtr<CefWindow> window) {
  saveUiState();
  ClearChromeApiHandler();
  overlay_controller_ = nullptr;
  overlay_ui_ = nullptr;
  overlay_view_ = nullptr;
  top_ui_ = nullptr;
  top_ui_view_ = nullptr;
  sidebar_ui_ = nullptr;
  sidebar_ui_view_ = nullptr;
  has_top_part_ = false;
  window_ = nullptr;
  shown_view_ = nullptr;
  content_views_.clear();
  right_column_ = nullptr;
  content_ = nullptr;
  root_layout_ = nullptr;
  right_layout_ = nullptr;
  BrowserTabs::instance()->setParentHandle(0);
  QCoreApplication::quit();
}
