#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <functional>

#include "include/cef_browser.h"
#include "include/cef_request_context.h"

// What sites may do and what they left behind.

// "https://example.com" of an address, or nothing for pages that are not from
// the web.
QString OriginOf(const QString& url);

// {geolocation: "allow" | "block" | "", ...}: what was decided for |origin|.
QJsonObject SitePermissions(CefRefPtr<CefRequestContext> context,
                            const QString& origin);
// [{origin, kind, value}] for every site something was decided for.
QJsonArray AllSitePermissions(CefRefPtr<CefRequestContext> context);
// |value| "" goes back to asking. False for an unknown |kind|.
bool SetSitePermission(CefRefPtr<CefRequestContext> context,
                       const QString& origin, const QString& kind,
                       const QString& value);

// Cookies and everything sites stored, of |origins| or, without any, of all
// sites. |host| is a browser whose profile it is about.
void ClearSiteData(CefRefPtr<CefBrowserHost> host, const QStringList& origins,
                   std::function<void()> done);
void ClearCache(CefRefPtr<CefBrowserHost> host, std::function<void()> done);
