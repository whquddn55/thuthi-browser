#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QString>

// One favorite as both devices see it. Ids differ between them, so an entry is
// known by its place: the names of the folders it is in, and its address (or,
// for a folder, its name).
struct SharedFavorite {
  QString path;  // the folders it is in, each name ending in U+001F
  bool folder = false;
  QString title;
  QString url;

  QString inside() const { return path + title + QChar(0x1f); }
  QString key() const {
    return folder ? 'D' + inside() : 'P' + path + QChar(0x1e) + url;
  }
};
using SharedFavorites = QList<SharedFavorite>;

// Without what would not survive the way to the other device.
QString CleanFavoriteText(QString text);
// In tree order without doubles, every folder in front of what is in it.
SharedFavorites TidyFavorites(const SharedFavorites& items);
QJsonArray FavoritesToWire(const SharedFavorites& tidy);
SharedFavorites FavoritesFromWire(const QJsonArray& wire);
// The same on both devices for the same favorites (see Link.kt).
QString FavoritesHash(const SharedFavorites& tidy);

// What both sides did since |base|, put together. What only one of them took
// away is gone, unless the other changed it. Without a base nothing is.
SharedFavorites MergeFavorites(const SharedFavorites& base,
                               const SharedFavorites& mine,
                               const SharedFavorites& theirs);
