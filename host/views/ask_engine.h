#pragma once

#include <QJsonObject>
#include <functional>
#include <optional>

#include "include/cef_browser.h"

// One call to the engine by way of its DevTools interface, for what CEF itself
// has no function for. |done| gets the result, or nothing when it failed or the
// page went away.
void AskEngine(CefRefPtr<CefBrowser> browser, const char* method,
               CefRefPtr<CefDictionaryValue> params,
               std::function<void(const std::optional<QJsonObject>&)> done);
