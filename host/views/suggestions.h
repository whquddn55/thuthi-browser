#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

class BrowserTabs;

// What the address bar offers for |text|, from the history, the favorites and
// the open tabs. Nothing typed leaves the browser for it; what does is in
// search_suggestions.h.
//   items: [{kind, title, url, favicon, tabId}], the first is what Enter does
//          kind: url | search | history | favorite | tab
//   rest, restUrl: how |text| goes on when it is the start of a known address
QJsonObject SuggestAddresses(const QString& text, const BrowserTabs* window);

// |items| and after them the searches in |found| that are not there yet.
QJsonArray WithSearches(const QJsonArray& items, const QString& text,
                        const QStringList& found, const QString& engine);
