#include "logins_sync.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QHash>
#include <QHostAddress>
#include <QJsonDocument>
#include <QList>
#include <QMap>
#include <QSet>
#include <QUrl>
#include <algorithm>
#include <memory>
#include <utility>

#include "browser_import.h"
#include "user_data.h"

namespace {

constexpr int kMostBytes = 3 << 20;  // a message of the link holds 4 MB
constexpr int kMostOfSite = 150;
constexpr int64_t kEpoch = 11644473600000;  // theirs begins in 1601

QString Text(const cef_string_t& text) {
  return QString::fromStdString(CefString(&text).ToString());
}

// Near enough to what belongs to one owner: example.com, example.co.kr.
QString SiteOf(QString host) {
  if (host.startsWith('.')) host.remove(0, 1);
  if (!QHostAddress(host).isNull()) return host;
  static const QSet<QString> second{"co", "com", "ac", "go", "or", "ne",
                                    "net", "org", "gov", "edu", "pe", "re"};
  const QStringList parts = host.toLower().split('.');
  const bool three = parts.size() > 2 && parts.last().size() == 2 &&
                     second.contains(parts.at(parts.size() - 2));
  return parts.mid(std::max<qsizetype>(0, parts.size() - (three ? 3 : 2)))
      .join('.');
}

// Google changes the cookies of a login all the time and ends it when an older
// one turns up from the other device.
bool Shared(const QString& site) {
  return !site.isEmpty() && !site.startsWith("google.") &&
         site != "youtube.com";
}

// What guards against robots knows the device, and says nothing of a login.
bool Noise(const QString& name) {
  static const QSet<QString> names{"__cf_bm", "cf_clearance", "_cfuvid",
                                   "__cflb",  "datadome",     "ak_bmsc",
                                   "bm_sv",   "bm_sz",        "bm_mi",
                                   "_abck"};
  return names.contains(name) || name.startsWith("incap_ses_") ||
         name.startsWith("visid_incap_");
}

// Every visitor gets one, logged in or not. Not reason enough to keep others out.
bool Plain(const QString& name) {
  static const QSet<QString> names{"JSESSIONID", "PHPSESSID",
                                   "ASP.NET_SessionId", "connect.sid"};
  return names.contains(name);
}

QString HashOf(const QJsonArray& cookies) {
  QStringList lines;
  for (const QJsonValue& v : cookies) {
    if (!v["o"].toBool()) continue;
    lines.append(v["h"].toString() + '\n' + v["n"].toString() + '\n' +
                 v["v"].toString());
  }
  lines.sort();
  return QString::fromLatin1(
      QCryptographicHash::hash(lines.join('\n').toUtf8(),
                               QCryptographicHash::Sha256)
          .left(16)
          .toHex());
}

using Sites = QHash<QString, QJsonArray>;

class Reader : public CefCookieVisitor {
 public:
  explicit Reader(std::function<void(Sites)> done) : done_(std::move(done)) {}
  // It is let go of after the last one, and also if there is none.
  ~Reader() override {
    QMetaObject::invokeMethod(
        qApp, [done = std::move(done_), sites = std::move(sites_)]() {
          done(sites);
        },
        Qt::QueuedConnection);
  }
  bool Visit(const CefCookie& cookie, int, int, bool&) override {
    const QString host = Text(cookie.domain);
    const QString name = Text(cookie.name);
    const QString site = SiteOf(host);
    if (!Shared(site) || Noise(name)) return true;
    QJsonObject o{{"n", name},
                  {"v", Text(cookie.value)},
                  {"h", host},
                  {"p", Text(cookie.path)},
                  {"s", cookie.secure != 0},
                  {"o", cookie.httponly != 0}};
    if (cookie.has_expires) {
      o["e"] = static_cast<double>(cookie.expires.val / 1000 - kEpoch);
    }
    if (cookie.same_site == CEF_COOKIE_SAME_SITE_NO_RESTRICTION) o["m"] = "none";
    if (cookie.same_site == CEF_COOKIE_SAME_SITE_LAX_MODE) o["m"] = "lax";
    if (cookie.same_site == CEF_COOKIE_SAME_SITE_STRICT_MODE) o["m"] = "strict";
    sites_[site].append(o);
    return true;
  }

 private:
  std::function<void(Sites)> done_;
  Sites sites_;
  IMPLEMENT_REFCOUNTING(Reader);
};

void ReadCookies(std::function<void(Sites)> done) {
  CefRefPtr<Reader> reader = new Reader(std::move(done));
  CefCookieManager::GetGlobalManager(nullptr)->VisitAllCookies(reader);
}

QSet<QString> Names(const QJsonArray& cookies) {
  QSet<QString> names;
  for (const QJsonValue& v : cookies) {
    if (v["o"].toBool()) names.insert(v["n"].toString());
  }
  return names;
}

// Whether |theirs| is more of a login than |mine|.
bool Better(const QJsonArray& mine, const QJsonArray& theirs) {
  const QSet<QString> here = Names(mine);
  const QSet<QString> there = Names(theirs);
  return std::any_of(there.begin(), there.end(),
                     [&here](const QString& n) { return !here.contains(n); }) &&
         std::all_of(here.begin(), here.end(), [&there](const QString& n) {
           return there.contains(n) || Plain(n);
         });
}

}  // namespace

void GatherLogins(std::function<void(QJsonArray)> done) {
  ReadCookies([done = std::move(done)](const Sites& all) {
    QMap<QString, QJsonArray> chosen;
    QSet<QString> looked;
    qsizetype size = 0;
    // The history has the newest first: those are the ones that must fit.
    for (const Visit& visit : UserData::instance()->history()) {
      const QString site = SiteOf(QUrl(visit.url).host());
      if (looked.contains(site)) continue;
      looked.insert(site);
      const QJsonArray cookies = all.value(site);
      if (cookies.size() > kMostOfSite || Names(cookies).isEmpty()) continue;
      const qsizetype more =
          QJsonDocument(cookies).toJson(QJsonDocument::Compact).size();
      if (size + more > kMostBytes) continue;
      size += more;
      chosen.insert(site, cookies);
    }
    QJsonArray sites;
    for (auto it = chosen.cbegin(); it != chosen.cend(); ++it) {
      sites.append(QJsonObject{{"s", it.key()}, {"c", it.value()}});
    }
    done(sites);
  });
}

void TakeLogins(const QJsonArray& sites, const QJsonObject& seen,
                std::function<void(QJsonObject)> done) {
  ReadCookies([sites, seen, done = std::move(done)](const Sites& mine) {
    QJsonObject next = seen;
    QList<ImportedCookie> take;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const QJsonValue& v : sites) {
      const QString site = v["s"].toString();
      const QJsonArray cookies = v["c"].toArray();
      if (!Shared(site) || cookies.size() > kMostOfSite) continue;
      const QString hash = HashOf(cookies);
      if (next[site].toString() == hash) continue;
      next[site] = hash;
      if (!Better(mine.value(site), cookies)) continue;
      for (const QJsonValue& c : cookies) {
        const QString host = c["h"].toString();
        const QString name = c["n"].toString();
        const qint64 end = static_cast<qint64>(c["e"].toDouble());
        if (SiteOf(host) != site || Noise(name) || (end && end < now)) continue;
        ImportedCookie to;
        CefCookie& cookie = to.cookie;
        CefString(&cookie.name) = name.toStdString();
        CefString(&cookie.value) = c["v"].toString().toStdString();
        CefString(&cookie.path) = c["p"].toString("/").toStdString();
        // Without a domain it stays with the one host, as it was.
        if (host.startsWith('.')) CefString(&cookie.domain) = host.toStdString();
        cookie.secure = c["s"].toBool();
        cookie.httponly = c["o"].toBool();
        cookie.has_expires = end != 0;
        if (end) cookie.expires.val = (end + kEpoch) * 1000;
        const QString same = c["m"].toString();
        cookie.same_site = same == "none"     ? CEF_COOKIE_SAME_SITE_NO_RESTRICTION
                           : same == "lax"    ? CEF_COOKIE_SAME_SITE_LAX_MODE
                           : same == "strict" ? CEF_COOKIE_SAME_SITE_STRICT_MODE
                                              : CEF_COOKIE_SAME_SITE_UNSPECIFIED;
        to.url = QString("%1://%2%3").arg(
            cookie.secure ? "https" : "http",
            host.startsWith('.') ? host.mid(1) : host, c["p"].toString("/"));
        take.append(to);
      }
    }
    if (!take.isEmpty()) KeepCookies(take, [](int) {});
    done(next);
  });
}
