#pragma once

#include <QString>

inline constexpr char kNewTabUrl[] = "thb://chrome/newtab.html";

// Adds a scheme to |raw| when it has none: http for local hosts (localhost,
// IP literals, single-label host:port), https otherwise.
QString NormalizeUrl(const QString& raw);

// True when |raw| reads as an address rather than a search query.
bool LooksLikeUrl(const QString& raw);

// Address bar input -> URL. Falls back to a search with |engine|
// ("bing" | "google" | "naver").
QString ResolveAddressInput(const QString& raw, const QString& engine);

QString SearchUrl(const QString& query, const QString& engine);
