#include "favorites_merge.h"

#include <QJsonObject>
#include <QSet>
#include <QStringList>
#include <algorithm>
#include <functional>

#include "monocypher.h"

namespace {

QStringList Keys(const SharedFavorites& items) {
  QStringList keys;
  for (const SharedFavorite& item : items) keys.append(item.key());
  return keys;
}

// The keys of |of| that are also in |in|, in their order.
QStringList Common(const QStringList& of, const QSet<QString>& in) {
  QStringList keys;
  for (const QString& key : of) {
    if (in.contains(key)) keys.append(key);
  }
  return keys;
}

QHash<QString, SharedFavorite> ByKey(const SharedFavorites& items) {
  QHash<QString, SharedFavorite> map;
  for (const SharedFavorite& item : items) map.insert(item.key(), item);
  return map;
}

}  // namespace

QString CleanFavoriteText(QString text) {
  for (QChar& c : text) {
    if (c.unicode() < 0x20) c = ' ';
  }
  return text;
}

SharedFavorites TidyFavorites(const SharedFavorites& items) {
  // A page may have come without its folder.
  SharedFavorites all;
  QSet<QString> seen;
  const auto add = [&](const SharedFavorite& item) {
    if (seen.contains(item.key())) return;
    seen.insert(item.key());
    all.append(item);
  };
  for (const SharedFavorite& item : items) {
    QString path;
    const QStringList names = item.path.split(QChar(0x1f), Qt::SkipEmptyParts);
    for (const QString& name : names) {
      add({path, true, name, QString()});
      path += name + QChar(0x1f);
    }
    add(item);
  }
  QHash<QString, SharedFavorites> inside;
  for (const SharedFavorite& item : std::as_const(all)) {
    inside[item.path].append(item);
  }
  SharedFavorites tidy;
  const std::function<void(const QString&)> walk = [&](const QString& path) {
    for (const SharedFavorite& item : inside.value(path)) {
      tidy.append(item);
      if (item.folder) walk(item.inside());
    }
  };
  walk(QString());
  return tidy;
}

QJsonArray FavoritesToWire(const SharedFavorites& tidy) {
  QHash<QString, int> at;
  QJsonArray wire;
  for (const SharedFavorite& item : tidy) {
    QJsonObject o;
    o["t"] = item.title;
    if (!item.folder) o["u"] = item.url;
    if (const int parent = at.value(item.path)) o["p"] = parent;
    wire.append(o);
    if (item.folder) at.insert(item.inside(), wire.size());
  }
  return wire;
}

SharedFavorites FavoritesFromWire(const QJsonArray& wire) {
  SharedFavorites items;
  QStringList inside{QString()};  // by position, counted from 1
  for (const QJsonValue& v : wire) {
    const QJsonObject o = v.toObject();
    SharedFavorite item;
    const int parent = o["p"].toInt();
    item.path = parent > 0 && parent < inside.size() ? inside.at(parent)
                                                     : QString();
    item.title = CleanFavoriteText(o["t"].toString());
    item.url = CleanFavoriteText(o["u"].toString());
    item.folder = item.url.isEmpty();
    inside.append(item.folder ? item.inside() : item.path);
    // Only what a browser may open from a list that came from elsewhere.
    if (!item.folder && !item.url.startsWith("https://") &&
        !item.url.startsWith("http://")) {
      continue;
    }
    if (!item.title.isEmpty()) items.append(item);
  }
  return TidyFavorites(items);
}

QString FavoritesHash(const SharedFavorites& tidy) {
  QString text;
  for (const SharedFavorite& item : tidy) {
    text += item.path + '\n' + item.title + '\n' + item.url + '\n';
  }
  const QByteArray bytes = text.toUtf8();
  QByteArray hash(16, Qt::Uninitialized);
  crypto_blake2b(reinterpret_cast<uint8_t*>(hash.data()), 16,
                 reinterpret_cast<const uint8_t*>(bytes.constData()),
                 static_cast<size_t>(bytes.size()));
  return QString::fromLatin1(hash.toHex());
}

SharedFavorites MergeFavorites(const SharedFavorites& base,
                               const SharedFavorites& mine,
                               const SharedFavorites& theirs) {
  const auto was = ByKey(base);
  const auto ours = ByKey(mine);
  const auto other = ByKey(theirs);
  QSet<QString> my_urls;
  for (const SharedFavorite& item : mine) my_urls.insert(item.url);

  // Pages keep a changed name. (A folder by another name is another folder.)
  QHash<QString, SharedFavorite> kept;
  for (auto it = ours.begin(); it != ours.end(); ++it) {
    const bool old = was.contains(it.key());
    const bool changed = old && was[it.key()].title != it->title;
    if (other.contains(it.key())) {
      SharedFavorite item = *it;
      if (old && !changed) item.title = other[it.key()].title;
      kept.insert(it.key(), item);
    } else if (!old || changed) {
      kept.insert(it.key(), *it);
    }
  }
  for (auto it = other.begin(); it != other.end(); ++it) {
    if (ours.contains(it.key())) continue;
    const bool old = was.contains(it.key());
    // The first time the same page may be in different folders.
    if (base.isEmpty() && !it->folder && my_urls.contains(it->url)) continue;
    if (!old || was[it.key()].title != it->title) kept.insert(it.key(), *it);
  }

  // The order is that of the side which changed it, else mine.
  const QStringList my_keys = Keys(mine), their_keys = Keys(theirs);
  const QStringList base_keys = Keys(base);
  const QSet<QString> base_set(base_keys.begin(), base_keys.end());
  const QSet<QString> my_set(my_keys.begin(), my_keys.end());
  const bool mine_moved =
      Common(my_keys, base_set) != Common(base_keys, my_set);
  const QStringList& first = mine_moved || base.isEmpty() ? my_keys : their_keys;
  const QStringList& second = &first == &my_keys ? their_keys : my_keys;
  QStringList order;
  for (const QString& key : first) {
    if (kept.contains(key)) order.append(key);
  }
  // What only the other has goes behind what is in front of it there.
  for (int i = 0; i < second.size(); ++i) {
    const QString& key = second.at(i);
    if (!kept.contains(key) || order.contains(key)) continue;
    int at = order.size();
    for (int j = i - 1; j >= 0; --j) {
      const SharedFavorite before = kept.value(second.at(j));
      if (before.title.isEmpty() || before.path != kept[key].path) continue;
      at = order.indexOf(second.at(j)) + 1;
      break;
    }
    order.insert(at, key);
  }
  SharedFavorites merged;
  for (const QString& key : std::as_const(order)) merged.append(kept[key]);
  return TidyFavorites(merged);
}
