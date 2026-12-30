#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <functional>

// The cookies that keep the user logged in, as the phone and this computer hand
// them to each other (PhoneLink). android/ has the same rules in SharedLogins.kt.
//
// Nobody can tell a login from any other cookie. So a site is only taken over
// if it brings a cookie of the kind that scripts cannot read which is not here
// yet, and none is here that it lacks: somebody who is not logged in there never
// ends a login here. What was offered once and is gone here now was ended on
// purpose, and does not come back.
//
// [{s: site, c: [{n, v, h: host, p: path, e: ms, s: secure, o: HttpOnly,
// m: none | lax | strict}]}]. A host with a dot in front is a domain.

// Those of the sites in the history of the user.
void GatherLogins(std::function<void(QJsonArray)> done);
// |seen| is what was offered before, {site: hash}; |done| gets the next one.
void TakeLogins(const QJsonArray& sites, const QJsonObject& seen,
                std::function<void(QJsonObject)> done);
