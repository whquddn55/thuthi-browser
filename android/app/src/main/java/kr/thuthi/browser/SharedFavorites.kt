package kr.thuthi.browser

import org.json.JSONArray
import org.json.JSONObject

/**
 * A favorite as the desktop browser sees it too (host/views/favorites_merge.*).
 * Ids differ there, so it is known by its place: the folders it is in, and its
 * address or, for a folder, its name.
 */
data class SharedFavorite(val path: String, val folder: Boolean, val title: String, val url: String = "") {
    val inside get() = path + title + '\u001f'
    val key get() = if (folder) "D$inside" else "P$path\u001e$url"
}

object SharedFavorites {
    fun clean(text: String) = text.map { if (it < ' ') ' ' else it }.joinToString("")

    /** In tree order without doubles, every folder in front of what is in it. */
    fun tidy(items: List<SharedFavorite>): List<SharedFavorite> {
        val seen = HashSet<String>()
        val inside = HashMap<String, MutableList<SharedFavorite>>()
        fun add(item: SharedFavorite) {
            if (seen.add(item.key)) inside.getOrPut(item.path) { mutableListOf() } += item
        }
        for (item in items) {
            var path = ""
            for (name in item.path.split('\u001f').filter { it.isNotEmpty() }) {
                add(SharedFavorite(path, true, name))
                path += name + '\u001f'
            }
            add(item)
        }
        val out = mutableListOf<SharedFavorite>()
        fun walk(path: String) {
            for (item in inside[path].orEmpty()) {
                out += item
                if (item.folder) walk(item.inside)
            }
        }
        walk("")
        return out
    }

    fun toWire(tidy: List<SharedFavorite>): JSONArray {
        val at = HashMap<String, Int>()
        val wire = JSONArray()
        for (item in tidy) {
            val o = JSONObject().put("t", item.title)
            if (!item.folder) o.put("u", item.url)
            at[item.path]?.let { o.put("p", it) }
            wire.put(o)
            if (item.folder) at[item.inside] = wire.length()
        }
        return wire
    }

    fun fromWire(wire: JSONArray): List<SharedFavorite> {
        val items = mutableListOf<SharedFavorite>()
        val inside = mutableListOf("") // by position, counted from 1
        for (o in wire.objects()) {
            val title = clean(o.optString("t"))
            val url = clean(o.optString("u"))
            val item = SharedFavorite(inside.getOrElse(o.optInt("p")) { "" }, url.isEmpty(), title, url)
            inside += if (item.folder) item.inside else item.path
            if (title.isNotEmpty() && (item.folder || Urls.isWeb(url))) items += item
        }
        return tidy(items)
    }

    /** What the hash is made of that tells whether two devices have the same. */
    fun text(tidy: List<SharedFavorite>) = tidy.joinToString("") { "${it.path}\n${it.title}\n${it.url}\n" }

    fun of(favorites: List<Favorite>): List<SharedFavorite> {
        val out = mutableListOf<SharedFavorite>()
        walk(favorites) { shared, _ -> out += shared }
        return tidy(out)
    }

    /** |shared| with the ids and icons that are here already. */
    fun adopt(shared: List<SharedFavorite>, favorites: List<Favorite>): List<Favorite> {
        val ours = HashMap<String, Int>()
        val icons = favorites.filter { it.icon.isNotEmpty() }.associate { it.url to it.icon }
        walk(favorites) { item, favorite -> ours.putIfAbsent(item.key, favorite.id) }
        var next = (favorites.maxOfOrNull { it.id } ?: 0) + 1
        val folders = HashMap<String, Int>()
        return shared.map { item ->
            val id = ours[item.key] ?: next++
            if (item.folder) folders[item.inside] = id
            Favorite(id, folders[item.path] ?: 0, item.folder, item.title, item.url, if (item.folder) "" else icons[item.url].orEmpty())
        }
    }

    private fun walk(favorites: List<Favorite>, parent: Int = 0, path: String = "", found: (SharedFavorite, Favorite) -> Unit) {
        for (f in favorites) {
            if (f.parent != parent) continue
            val shared = SharedFavorite(path, f.folder, clean(f.title).ifEmpty { if (f.folder) "폴더" else f.url }, if (f.folder) "" else clean(f.url))
            found(shared, f)
            if (f.folder) walk(favorites, f.id, shared.inside, found)
        }
    }
}
