package kr.thuthi.browser

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.util.AtomicFile
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.util.concurrent.Executors

data class Favorite(
    val id: Int, var parent: Int, val folder: Boolean, var title: String,
    var url: String = "", var icon: String = "",
)

data class Visit(var title: String, val url: String, val time: Long)
/** On the start page. */
data class Shortcut(val title: String, val url: String)
data class Workspace(val id: Int, val name: String, val urls: List<String>)

/** The elements that are objects; a damaged file must not keep the app from starting. */
fun JSONArray?.objects(): List<JSONObject> =
    if (this == null) emptyList() else (0 until length()).mapNotNull { optJSONObject(it) }

/**
 * Favorites, history, workspaces, settings and what sites may do.
 * Everything here runs on the main thread; only the files are written elsewhere.
 */
class UserData(context: Context) {
    private val dir: File = context.filesDir
    private val handler = Handler(Looper.getMainLooper())
    private val writer = Executors.newSingleThreadExecutor()
    private var historyChanged = false

    val settings: JSONObject
    val favorites = mutableListOf<Favorite>()
    val history = ArrayDeque<Visit>() // newest first
    val workspaces = mutableListOf<Workspace>()
    var shortcuts: List<Shortcut>
        private set

    /** origin -> what ("camera", "microphone", "location", "popups") -> allowed */
    val permissions = HashMap<String, JSONObject>()

    init {
        val saved = read("thuthi-ui.json")
        settings = settingsFrom(saved)
        shortcuts = shortcutsFrom(saved.optJSONArray("shortcuts"))
        for (o in saved.optJSONArray("favorites").objects()) {
            favorites += Favorite(o.getInt("id"), o.optInt("parent"), o.optBoolean("folder"),
                o.optString("title"), o.optString("url"), o.optString("icon"))
        }
        for (o in saved.optJSONArray("workspaces").objects()) {
            val urls = o.optJSONArray("urls") ?: JSONArray()
            workspaces += Workspace(o.getInt("id"), o.optString("name"),
                (0 until urls.length()).map { urls.getString(it) })
        }
        saved.optJSONObject("permissions")?.let { p ->
            for (origin in p.keys()) permissions[origin] = p.getJSONObject(origin)
        }
        for (o in read("thuthi-history.json").optJSONArray("visits").objects()) {
            history += Visit(o.optString("title"), o.optString("url"), o.optLong("time"))
        }
    }

    private fun read(name: String): JSONObject = try {
        JSONObject(AtomicFile(File(dir, name)).readFully().decodeToString())
    } catch (_: Exception) {
        JSONObject()
    }

    // ---- settings

    fun flag(key: String) = settings.optBoolean(key)
    fun text(key: String): String = settings.optString(key)
    fun number(key: String) = settings.optInt(key)

    fun set(key: String, value: Any): Boolean {
        val typed: Any = if (settings.opt(key) is Int) value.toString().toIntOrNull() ?: return false else value
        if (!valid(settings, key, typed)) return false
        settings.put(key, typed)
        save()
        return true
    }

    // ---- favorites

    private fun nextFavorite() = (favorites.maxOfOrNull { it.id } ?: 0) + 1
    fun favoriteOf(url: String) = favorites.find { !it.folder && it.url == url }

    fun addFavorite(url: String, title: String, icon: String, parent: Int = 0): Int {
        favoriteOf(url)?.let { return it.id }
        val id = nextFavorite()
        favorites += Favorite(id, folderOr0(parent), false, title.ifBlank { url }, url, icon)
        save()
        return id
    }

    fun addFolder(title: String, parent: Int): Int {
        val id = nextFavorite()
        favorites += Favorite(id, folderOr0(parent), true, title.ifBlank { "새 폴더" })
        save()
        return id
    }

    private fun folderOr0(id: Int) = if (favorites.any { it.id == id && it.folder }) id else 0

    private fun within(id: Int): Set<Int> {
        val ids = mutableSetOf(id)
        do {
            val more = favorites.filter { it.parent in ids && it.id !in ids }.map { it.id }
            ids += more
        } while (more.isNotEmpty())
        return ids
    }

    fun updateFavorite(id: Int, title: String, url: String, parent: Int) {
        val f = favorites.find { it.id == id } ?: return
        if (title.isNotBlank()) f.title = title.trim()
        if (!f.folder && url.isNotBlank()) Urls.normalize(url).let { if (Urls.isWeb(it) && Urls.origin(it).isNotEmpty()) f.url = it }
        // A folder cannot go into itself.
        if (parent != f.parent && parent !in within(id)) f.parent = folderOr0(parent)
        save()
    }

    fun moveFavorite(id: Int, down: Boolean) {
        val f = favorites.find { it.id == id } ?: return
        val same = favorites.filter { it.parent == f.parent }
        val other = same.getOrNull(same.indexOf(f) + if (down) 1 else -1) ?: return
        val a = favorites.indexOf(f)
        val b = favorites.indexOf(other)
        favorites[a] = other
        favorites[b] = f
        save()
    }

    fun removeFavorite(id: Int) {
        val gone = within(id)
        favorites.removeAll { it.id in gone }
        save()
    }

    /** Returns how many pages were new. */
    fun importFavorites(items: List<Favorite>): Int {
        val ids = HashMap<Int, Int>()
        var added = 0
        for (item in items) {
            val parent = ids[item.parent] ?: 0
            if (item.folder) {
                ids[item.id] = favorites.find { it.folder && it.parent == parent && it.title == item.title }?.id
                    ?: nextFavorite().also { favorites += item.copy(id = it, parent = parent) }
            } else if (favoriteOf(item.url) == null) {
                favorites += item.copy(id = nextFavorite(), parent = parent)
                ++added
            }
        }
        save()
        return added
    }

    fun replaceFavorites(items: List<Favorite>) {
        favorites.clear()
        favorites += items
        save()
    }

    // ---- history

    fun visit(url: String, title: String) {
        if (!Urls.isWeb(url)) return
        val now = System.currentTimeMillis()
        val last = history.firstOrNull()
        if (last != null && last.url == url && now - last.time < 30_000) return
        history.addFirst(Visit(title, url, now))
        while (history.size > 5000) history.removeLast()
        historyChanged = true
        save()
    }

    fun titled(url: String, title: String) {
        val visit = history.take(20).find { it.url == url } ?: return
        if (visit.title == title) return
        visit.title = title
        historyChanged = true
        save()
    }

    fun forget(url: String, time: Long) {
        history.removeAll { it.url == url && it.time == time }
        historyChanged = true
        save()
    }

    fun clearHistory(since: Long) {
        history.removeAll { it.time >= since }
        historyChanged = true
        save()
    }

    // ---- the start page

    /** At |at|, or as a new one behind the others. Whether it is one that can be opened. */
    fun setShortcut(at: Int, title: String, url: String): Boolean {
        val made = shortcut(title, url) ?: return false
        if (at !in shortcuts.indices && shortcuts.size >= MOST_SHORTCUTS) return false
        shortcuts = if (at in shortcuts.indices) shortcuts.mapIndexed { i, old -> if (i == at) made else old } else shortcuts + made
        save()
        return true
    }

    fun removeShortcut(at: Int) {
        shortcuts = shortcuts.filterIndexed { i, _ -> i != at }
        save()
    }

    /** |order|: which one of those there are now goes to each place. */
    fun orderShortcuts(order: List<Int>) {
        if (order.sorted() != shortcuts.indices.toList()) return
        shortcuts = order.map { shortcuts[it] }
        save()
    }

    fun usualShortcuts() {
        shortcuts = USUAL
        save()
    }

    // ---- workspaces and permissions

    fun addWorkspace(name: String, urls: List<String>) {
        val id = (workspaces.maxOfOrNull { it.id } ?: 0) + 1
        workspaces += Workspace(id, name.ifBlank { "작업 공간 $id" }, urls)
        save()
    }

    fun removeWorkspace(id: Int) {
        workspaces.removeAll { it.id == id }
        save()
    }

    /** null: not decided. */
    fun permission(origin: String, what: String): Boolean? =
        permissions[origin]?.let { if (it.has(what)) it.getBoolean(what) else null }

    fun setPermission(origin: String, what: String, allowed: Boolean?) {
        if (origin.isEmpty()) return
        val o = permissions.getOrPut(origin) { JSONObject() }
        if (allowed == null) o.remove(what) else o.put(what, allowed)
        if (o.length() == 0) permissions.remove(origin)
        save()
    }

    // ---- saving

    private val saveNow = Runnable { flush() }

    private var saving = false

    /** Soon. What changes until then does not put it off, or a busy page could do so for ever. */
    fun save() {
        if (saving) return
        saving = true
        handler.postDelayed(saveNow, 800)
    }

    /** Called after something was saved. */
    var saved: () -> Unit = {}

    fun flush() {
        handler.removeCallbacks(saveNow)
        saving = false
        saved()
        val o = JSONObject().put("version", VERSION).put("settings", settings)
        o.put("favorites", favoritesJson())
        o.put("workspaces", workspacesJson())
        // Else who never changed them would keep the ones of this version.
        if (shortcuts != USUAL) o.put("shortcuts", shortcutsJson())
        o.put("permissions", JSONObject(permissions as Map<*, *>))
        write("thuthi-ui.json", o.toString())
        if (historyChanged) {
            historyChanged = false
            write("thuthi-history.json", JSONObject().put("visits", JSONArray(history.map(::visitJson))).toString())
        }
    }

    fun write(name: String, text: String) {
        writer.execute {
            val file = AtomicFile(File(dir, name))
            try {
                val out = file.startWrite()
                try {
                    out.write(text.toByteArray())
                    file.finishWrite(out)
                } catch (e: Exception) {
                    file.failWrite(out)
                }
            } catch (_: Exception) {
            }
        }
    }

    fun erase(name: String) = writer.execute { AtomicFile(File(dir, name)).delete() }

    fun favoritesJson() = JSONArray(favorites.map {
        JSONObject().put("id", it.id).put("parent", it.parent).put("folder", it.folder)
            .put("title", it.title).put("url", it.url).put("icon", it.icon)
    })

    fun shortcutsJson() = JSONArray(shortcuts.map { JSONObject().put("title", it.title).put("url", it.url) })

    fun workspacesJson() = JSONArray(workspaces.map {
        JSONObject().put("id", it.id).put("name", it.name).put("urls", JSONArray(it.urls))
    })

    fun visitJson(v: Visit): JSONObject =
        JSONObject().put("title", v.title).put("url", v.url).put("time", v.time)

    companion object {
        const val VERSION = 2 // of the file

        /** The settings in |saved|, which may be damaged or from an older version. */
        fun settingsFrom(saved: JSONObject): JSONObject {
            val settings = JSONObject(DEFAULTS)
            saved.optJSONObject("settings")?.let { s ->
                for (key in s.keys()) if (valid(settings, key, s.get(key))) settings.put(key, s.get(key))
            }
            // Bing came first until 0.6.1, and was saved whether or not anyone chose it.
            if (saved.optInt("version") < VERSION && settings.optString("searchEngine") == "bing") {
                settings.put("searchEngine", "google")
            }
            return settings
        }

        const val MOST_SHORTCUTS = 12
        val USUAL = listOf(Shortcut("YouTube", "https://m.youtube.com/"), Shortcut("NAVER", "https://m.naver.com/"),
            Shortcut("GitHub", "https://github.com/"), Shortcut("위키백과", "https://ko.wikipedia.org/"),
            Shortcut("Gmail", "https://mail.google.com/"), Shortcut("Google", "https://www.google.com/"))

        /** The ones in the file: all may have been taken away, which is not the same as none being there. */
        fun shortcutsFrom(saved: JSONArray?): List<Shortcut> =
            if (saved == null) USUAL else saved.objects().mapNotNull { shortcut(it.optString("title"), it.optString("url")) }.take(MOST_SHORTCUTS)

        fun shortcut(title: String, url: String): Shortcut? {
            if (!Urls.looksLikeUrl(url) || url.length > 2000) return null
            val to = Urls.normalize(url)
            val host = Urls.host(to).ifEmpty { return null }
            return Shortcut(title.trim().take(40).ifEmpty { host }, to)
        }

        private fun valid(settings: JSONObject, key: String, value: Any): Boolean {
            val choices = CHOICES[key]
            return if (key == "toolbar") value is String && Toolbar.valid(value)
            else if (choices != null) value.toString() in choices
            else settings.has(key) && settings.get(key) is Boolean && value is Boolean
        }

        private const val DEFAULTS = """{"searchEngine":"google","searchSuggestions":true,"theme":"system","restoreTabs":true,
            "addressBottom":false,"fixToolbar":true,"fixAddress":false,"toolbar":"back,forward,newTab,tabs,menu","textSize":100,"uiSize":100,"blockPopups":false,
            "askDownload":false,"savePasswords":true,"linkComputer":true,"lockVault":15,"translateTo":"ko",
            "offerTranslation":true,"remote":false,"autoUpdate":true}"""
        private val CHOICES = mapOf(
            "searchEngine" to listOf("google", "naver", "bing"),
            "theme" to listOf("system", "light", "dark"),
            "textSize" to (50..200 step 5).map { "$it" },
            "uiSize" to (80..150 step 5).map { "$it" },
            "lockVault" to listOf("0", "5", "15", "60"),
            "translateTo" to listOf("ko", "en", "ja", "zh", "es", "fr", "de", "it", "pt", "ru", "vi", "th", "id"),
        )
    }
}
