#include "site_data.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <QUrl>
#include <algorithm>

#include "include/cef_cookie.h"
#include "include/cef_parser.h"
#include "include/cef_values.h"
#include "user_data.h"

namespace {

struct PermissionKind {
  const char* name;  // what our pages call it
  cef_content_setting_types_t type;
  const char* pref;  // where Chromium keeps its exceptions
};

constexpr PermissionKind kKinds[] = {
    {"geolocation", CEF_CONTENT_SETTING_TYPE_GEOLOCATION, "geolocation"},
    {"camera", CEF_CONTENT_SETTING_TYPE_MEDIASTREAM_CAMERA,
     "media_stream_camera"},
    {"microphone", CEF_CONTENT_SETTING_TYPE_MEDIASTREAM_MIC,
     "media_stream_mic"},
    {"notifications", CEF_CONTENT_SETTING_TYPE_NOTIFICATIONS, "notifications"},
    {"popups", CEF_CONTENT_SETTING_TYPE_POPUPS, "popups"},
    {"clipboard", CEF_CONTENT_SETTING_TYPE_CLIPBOARD_READ_WRITE, "clipboard"},
    {"downloads", CEF_CONTENT_SETTING_TYPE_AUTOMATIC_DOWNLOADS,
     "automatic_downloads"},
    {"sound", CEF_CONTENT_SETTING_TYPE_SOUND, "sound"},
    {"javascript", CEF_CONTENT_SETTING_TYPE_JAVASCRIPT, "javascript"},
};

// The exceptions of one kind: {"https://example.com:443,*": {setting: 1}}.
QMap<QString, QString> Exceptions(CefRefPtr<CefRequestContext> context,
                                  const PermissionKind& kind) {
  QMap<QString, QString> found;
  CefRefPtr<CefValue> value = context->GetPreference(
      std::string("profile.content_settings.exceptions.") + kind.pref);
  if (!value || value->GetType() != VTYPE_DICTIONARY) return found;
  const QJsonObject all =
      QJsonDocument::fromJson(
          QByteArray::fromStdString(
              CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString()))
          .object();
  for (auto it = all.begin(); it != all.end(); ++it) {
    const QString origin = OriginOf(it.key().section(',', 0, 0));
    const int setting = it.value().toObject()["setting"].toInt();
    if (origin.isEmpty()) continue;
    if (setting == CEF_CONTENT_SETTING_VALUE_ALLOW) {
      found.insert(origin, "allow");
    } else if (setting == CEF_CONTENT_SETTING_VALUE_BLOCK) {
      found.insert(origin, "block");
    }
  }
  return found;
}

class Completion : public CefCompletionCallback,
                   public CefDeleteCookiesCallback {
 public:
  explicit Completion(std::function<void()> done) : done_(std::move(done)) {}
  void OnComplete() override { done_(); }
  void OnComplete(int num_deleted) override { done_(); }

 private:
  const std::function<void()> done_;
  IMPLEMENT_REFCOUNTING(Completion);
};

// Deletes the cookies |hosts| get to see, also those shared with the rest of
// their domain. Asking for the cookies of an address leaves those out.
class CookieSweep : public CefCookieVisitor {
 public:
  CookieSweep(QStringList hosts, std::function<void()> done)
      : hosts_(std::move(hosts)), done_(std::move(done)) {}
  ~CookieSweep() override {
    QMetaObject::invokeMethod(QCoreApplication::instance(), done_,
                              Qt::QueuedConnection);
  }
  bool Visit(const CefCookie& cookie, int count, int total,
             bool& delete_cookie) override {
    const QString domain =
        QString::fromStdString(CefString(&cookie.domain).ToString());
    delete_cookie = std::any_of(
        hosts_.begin(), hosts_.end(), [&domain](const QString& host) {
          return domain.startsWith('.') ? ('.' + host).endsWith(domain)
                                        : host == domain;
        });
    return true;
  }

 private:
  const QStringList hosts_;
  const std::function<void()> done_;
  IMPLEMENT_REFCOUNTING(CookieSweep);
};

// Collects the sites cookies are from. The last reference to it goes when all
// have been seen, also when there are none.
class CookieSites : public CefCookieVisitor {
 public:
  explicit CookieSites(std::function<void(const QSet<QString>&)> done)
      : done_(std::move(done)) {}
  ~CookieSites() override {
    // Visiting happens on the UI thread, but letting go may not.
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        [done = done_, sites = sites_]() { done(sites); },
        Qt::QueuedConnection);
  }
  bool Visit(const CefCookie& cookie, int count, int total,
             bool& delete_cookie) override {
    QString domain =
        QString::fromStdString(CefString(&cookie.domain).ToString());
    if (domain.startsWith('.')) domain.remove(0, 1);
    sites_.insert("https://" + domain);
    sites_.insert("http://" + domain);
    return true;
  }

 private:
  const std::function<void(const QSet<QString>&)> done_;
  QSet<QString> sites_;
  IMPLEMENT_REFCOUNTING(CookieSites);
};

void ClearStorage(CefRefPtr<CefBrowserHost> host, const QString& origin) {
  CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
  params->SetString("origin", origin.toStdString());
  params->SetString("storageTypes", "all");
  host->ExecuteDevToolsMethod(0, "Storage.clearDataForOrigin", params);
}

}  // namespace

QString OriginOf(const QString& url) {
  const QUrl parsed(url);
  const QString scheme = parsed.scheme();
  if ((scheme != "https" && scheme != "http") || parsed.host().isEmpty()) {
    return QString();
  }
  QString origin =
      scheme + "://" + parsed.host(QUrl::FullyEncoded).toLower();
  const int port = parsed.port();
  if (port > 0 && port != (scheme == "https" ? 443 : 80)) {
    origin += ':' + QString::number(port);
  }
  return origin;
}

QJsonObject SitePermissions(CefRefPtr<CefRequestContext> context,
                            const QString& origin) {
  QJsonObject permissions;
  for (const PermissionKind& kind : kKinds) {
    permissions[QLatin1String(kind.name)] =
        Exceptions(context, kind).value(origin);
  }
  return permissions;
}

QJsonArray AllSitePermissions(CefRefPtr<CefRequestContext> context) {
  QMap<QString, QJsonArray> sites;
  for (const PermissionKind& kind : kKinds) {
    const QMap<QString, QString> exceptions = Exceptions(context, kind);
    for (auto it = exceptions.begin(); it != exceptions.end(); ++it) {
      QJsonObject o;
      o["origin"] = it.key();
      o["kind"] = kind.name;
      o["value"] = it.value();
      sites[it.key()].append(o);
    }
  }
  QJsonArray all;
  for (const QJsonArray& site : std::as_const(sites)) {
    for (const QJsonValue& entry : site) all.append(entry);
  }
  return all;
}

bool SetSitePermission(CefRefPtr<CefRequestContext> context,
                       const QString& origin, const QString& kind,
                       const QString& value) {
  if (OriginOf(origin).isEmpty()) return false;
  for (const PermissionKind& known : kKinds) {
    if (kind != QLatin1String(known.name)) continue;
    context->SetContentSetting(
        origin.toStdString(), origin.toStdString(), known.type,
        value == "allow"   ? CEF_CONTENT_SETTING_VALUE_ALLOW
        : value == "block" ? CEF_CONTENT_SETTING_VALUE_BLOCK
                           : CEF_CONTENT_SETTING_VALUE_DEFAULT);
    return true;
  }
  return false;
}

void ClearSiteData(CefRefPtr<CefBrowserHost> host, const QStringList& origins,
                   std::function<void()> done) {
  CefRefPtr<CefCookieManager> cookies =
      host->GetRequestContext()->GetCookieManager(nullptr);
  if (!origins.isEmpty()) {
    QStringList hosts;
    for (const QString& origin : origins) {
      ClearStorage(host, origin);
      hosts.append(QUrl(origin).host());
    }
    cookies->VisitAllCookies(new CookieSweep(hosts, std::move(done)));
    return;
  }
  // There is no way to ask which sites stored something. These are all that
  // ever were in a page, plus those from before that was written down.
  cookies->VisitAllCookies(new CookieSites([host, cookies, done](
                                               const QSet<QString>& sites) {
    QSet<QString> all = sites;
    UserData* data = UserData::instance();
    all.unite(data->seenOrigins());
    for (const Visit& visit : data->history()) {
      const QString origin = OriginOf(visit.url);
      if (!origin.isEmpty()) all.insert(origin);
    }
    for (const QString& origin : std::as_const(all)) ClearStorage(host, origin);
    data->forgetSeenOrigins();
    cookies->DeleteCookies(CefString(), CefString(), new Completion(done));
  }));
}

void ClearCache(CefRefPtr<CefBrowserHost> host, std::function<void()> done) {
  host->GetRequestContext()->ClearHttpCache(new Completion(std::move(done)));
}
