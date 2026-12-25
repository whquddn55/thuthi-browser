#pragma once

#include <QJsonObject>
#include <QString>

class BrowserTabs;

// What the address bar offers for |text|, from the history, the favorites and
// the open tabs. Nothing typed leaves the browser for it.
//   items: [{kind, title, url, favicon, tabId}], the first is what Enter does
//          kind: url | search | history | favorite | tab
//   rest, restUrl: how |text| goes on when it is the start of a known address
QJsonObject SuggestAddresses(const QString& text, const BrowserTabs* window);
