#include "suggestions.h"

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QUrl>
#include <algorithm>
#include <cmath>

#include "all_tabs.h"
#include "browser_tab.h"
#include "browser_tabs.h"
#include "url_util.h"
#include "user_data.h"

namespace {

constexpr int kMaxMatches = 7;

struct Candidate {
  QString kind;
  QString title;
  QString url;
  QString favicon;
  int tab_id = 0;
  int visits = 0;
  qint64 last = 0;
  double score = 0;
};

// An address the way people type it: no scheme, no lonely slash at the end.
QString Shown(const QString& url) {
  QString shown = url;
  for (const char* scheme : {"https://", "http://"}) {
    if (shown.startsWith(QLatin1String(scheme))) {
      shown.remove(0, static_cast<int>(qstrlen(scheme)));
      break;
    }
  }
  if (shown.count('/') == 1 && shown.endsWith('/')) shown.chop(1);
  return shown;
}

// Whether |word| starts a word somewhere in |text|.
bool StartsWord(const QString& text, const QString& word) {
  for (qsizetype at = text.indexOf(word); at >= 0;
       at = text.indexOf(word, at + 1)) {
    if (at == 0 || !text.at(at - 1).isLetterOrNumber()) return true;
  }
  return false;
}

// 0 when a word is not found at all.
double Match(const QStringList& words, const QString& url,
             const QString& title) {
  QString address = Shown(url).toLower();
  if (address.startsWith("www.")) address.remove(0, 4);
  const QString host = address.section('/', 0, 0);
  const QString name = title.toLower();
  double total = 0;
  for (const QString& word : words) {
    double best = 0;
    if (address.startsWith(word)) {
      best = 100;
    } else if (host.contains('.' + word)) {
      best = 60;
    } else if (name.startsWith(word)) {
      best = 55;
    } else if (StartsWord(name, word)) {
      best = 45;
    } else if (StartsWord(address, word)) {
      best = 40;
    } else if (name.contains(word) || address.contains(word)) {
      best = 20;
    } else {
      return 0;
    }
    total += best;
  }
  return total / static_cast<double>(words.size());
}

QJsonObject ToJson(const Candidate& c) {
  QJsonObject o;
  o["kind"] = c.kind;
  o["title"] = c.title;
  o["url"] = c.url;
  o["shown"] = Shown(c.url);
  if (!c.favicon.isEmpty()) o["favicon"] = c.favicon;
  if (c.tab_id) o["tabId"] = c.tab_id;
  return o;
}

}  // namespace

QJsonObject SuggestAddresses(const QString& text, const BrowserTabs* window) {
  QJsonObject reply;
  const QString typed = text.trimmed();
  if (typed.isEmpty()) return reply;
  const UserData* data = UserData::instance();
  QString key = typed.toLower();
  for (const char* scheme : {"https://", "http://"}) {
    if (key.startsWith(QLatin1String(scheme))) {
      key.remove(0, static_cast<int>(qstrlen(scheme)));
    }
  }
  if (key.isEmpty()) return reply;
  QStringList words = key.split(' ', Qt::SkipEmptyParts);
  if (words.first().startsWith("www.") && words.first().size() > 4) {
    words.first().remove(0, 4);
  }

  QHash<QString, Candidate> found;
  for (const Visit& visit : data->history()) {
    Candidate& c = found[visit.url];
    if (c.visits++ == 0) {
      c = {"history", visit.title, visit.url, QString(), 0, 1, visit.time};
    }
  }
  for (const Favorite& favorite : data->favorites()) {
    if (favorite.folder) continue;
    Candidate& c = found[favorite.url];
    c.kind = "favorite";
    c.url = favorite.url;
    c.title = favorite.title;
    c.favicon = favorite.favicon;
  }
  for (const BrowserTabs* other : AllTabs::instance()->windows()) {
    if (other->isPrivate() != window->isPrivate()) continue;
    for (const BrowserTab* tab : other->tabList()) {
      if (tab->isAside() || tab == window->activeTab() ||
          tab->url().startsWith("thb://") || tab->url() == "about:blank") {
        continue;
      }
      Candidate& c = found[tab->url()];
      c.kind = "tab";
      c.url = tab->url();
      c.title = tab->title();
      c.favicon = tab->faviconUrl();
      c.tab_id = tab->id();
    }
  }

  QList<Candidate> matches;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  for (Candidate& c : found) {
    const double match = Match(words, c.url, c.title);
    if (match <= 0) continue;
    const double days = static_cast<double>(now - c.last) / 86400000.0;
    c.score = match + std::min(60.0, 12 * std::log2(1.0 + c.visits)) +
              (c.last ? 20 * std::exp(-days / 14) : 0) +
              (c.kind == "favorite" ? 30 : c.kind == "tab" ? 15 : 0);
    // The front page of a site before what is below it.
    c.score -= std::min(10.0, 2.0 * Shown(c.url).count('/'));
    matches.append(c);
  }
  std::sort(matches.begin(), matches.end(),
            [](const Candidate& a, const Candidate& b) {
              return a.score != b.score ? a.score > b.score : a.url < b.url;
            });

  // The first address that starts with what was typed completes it: up to the
  // end of the host, or all of it once the path is being typed.
  Candidate first;
  if (words.size() == 1 && !typed.contains(' ')) {
    for (const Candidate& c : std::as_const(matches)) {
      QString shown = Shown(c.url);
      if (!key.startsWith("www.") && shown.startsWith("www.")) {
        shown.remove(0, 4);
      }
      const bool in_path = key.contains('/');
      if (!in_path) shown = shown.section('/', 0, 0);
      if (!shown.toLower().startsWith(key) || shown.contains('?')) continue;
      QUrl target(c.url);
      if (!in_path) {
        target.setPath("/");
        target.setQuery(QString());
        target.setFragment(QString());
      }
      first.kind = "url";
      first.url = target.toString(QUrl::FullyEncoded);
      first.title = shown;
      reply["rest"] = shown.mid(key.size());
      reply["restUrl"] = first.url;
      break;
    }
  }

  const QString engine = data->settings().search_engine;
  const QString resolved = ResolveAddressInput(typed, engine);
  Candidate search;
  search.kind = "search";
  search.title = typed;
  search.url = SearchUrl(typed, engine);
  const bool is_search = resolved == search.url;
  if (first.url.isEmpty() && !is_search) {
    first.kind = "url";
    first.title = typed;
    first.url = resolved;
  }

  QJsonArray items;
  if (!first.url.isEmpty()) items.append(ToJson(first));
  items.append(ToJson(search));
  int left = kMaxMatches;
  for (const Candidate& c : std::as_const(matches)) {
    if (c.url == first.url && c.kind != "tab") {
      // One line for it, with the name of the page.
      QJsonObject line = items.first().toObject();
      if (!c.title.isEmpty()) line["title"] = c.title;
      if (!c.favicon.isEmpty()) line["favicon"] = c.favicon;
      items[0] = line;
      continue;
    }
    if (left-- == 0) break;
    items.append(ToJson(c));
  }
  reply["items"] = items;
  return reply;
}

QJsonArray WithSearches(const QJsonArray& items, const QString& text,
                        const QStringList& found, const QString& engine) {
  constexpr int kLines = 10;
  constexpr int kSearches = 4;  // of them at least, if there are as many
  const QString typed = text.simplified();
  QList<QJsonValue> searches;
  for (const QString& word : found) {
    if (word.compare(typed, Qt::CaseInsensitive) == 0) continue;
    if (searches.size() == kLines) break;
    searches.append(QJsonObject{{"kind", "search"},
                                {"title", word},
                                {"url", SearchUrl(word, engine)},
                                {"proposed", true}});
  }
  QJsonArray lines = items;
  while (!searches.isEmpty() &&
         lines.size() > kLines - std::min<int>(kSearches, searches.size())) {
    lines.removeLast();
  }
  for (const QJsonValue& search : std::as_const(searches)) {
    if (lines.size() == kLines) break;
    lines.append(search);
  }
  return lines;
}
