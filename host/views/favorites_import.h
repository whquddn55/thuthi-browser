#pragma once

#include <QList>
#include <QString>

#include "user_data.h"

// A profile of another browser that has favorites.
struct ImportSource {
  QString id;    // path of its Bookmarks file
  QString name;  // "Microsoft Edge (개인)"
};
QList<ImportSource> FindImportSources();

// Both give items whose ids and parents refer to each other; see
// UserData::importFavorites().
QList<Favorite> ReadChromiumBookmarks(const QString& path);
// The file every browser exports to and imports from.
QList<Favorite> ReadBookmarksHtml(const QString& path);
