package kr.thuthi.browser

import android.os.Bundle
import android.os.Parcel
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

/** The open tabs, their groups, and bringing them back after a restart. */
class Tabs(private val app: MainActivity) {
    val all = mutableListOf<Tab>()
    val groups = mutableListOf<Group>()

    /** One that was closed, and all it takes to bring it back to where it was. */
    class Closed(val tab: Tab, val at: Int, val group: Group?, val wasActive: Boolean, val step: Int)
    val closed = mutableListOf<Closed>()
    var step = 0 // those closed at once have the same

    var active: Tab? = null
    private var nextId = 1
    private val states = File(app.filesDir, "tabs").apply { mkdirs() }
    private val pictures = File(app.filesDir, "tab-pictures").apply { mkdirs() }

    fun add(private: Boolean, opener: Tab?): Tab {
        val tab = Tab(nextId++, private)
        tab.opener = opener?.id ?: 0
        tab.agent = opener?.agent == true
        tab.desktop = opener?.desktop == true
        // Next to where it came from, after the others from there.
        val at = opener?.let { o -> all.indexOfLast { it === o || it.opener == o.id } } ?: -1
        if (at < 0) all += tab else all.add(at + 1, tab)
        return tab
    }

    /** What the tab looked like when it was last in front, also before a restart. */
    fun picture(tab: Tab): String {
        if (tab.thumbnail.isEmpty() && !tab.private) {
            val file = File(pictures, "${tab.id}")
            if (file.exists()) try { tab.thumbnail = Images.jpegUrl(file.readBytes()) } catch (_: Exception) {}
        }
        return tab.thumbnail
    }

    fun setPicture(tab: Tab, jpeg: ByteArray) {
        if (tab !in all) return
        tab.thumbnail = Images.jpegUrl(jpeg)
        if (!tab.private && !tab.agent) try { File(pictures, "${tab.id}").writeBytes(jpeg) } catch (_: Exception) {}
    }

    /** The tab to show when |tab| is closed: the one it came from, else its neighbour. */
    fun afterClosing(tab: Tab): Tab? {
        all.find { it.id == tab.opener }?.let { return it }
        val same = all.filter { it.private == tab.private }
        val at = same.indexOf(tab)
        return same.getOrNull(at + 1) ?: same.getOrNull(at - 1) ?: all.lastOrNull { it !== tab }
    }

    /** As the user sees them: the groups, and then what is in none. */
    fun shown(private: Boolean) = shown(all, groups, private)

    /** The one before (-1) or after (1) |tab|. */
    fun beside(tab: Tab, by: Int): Tab? = shown(tab.private).let { it.getOrNull(it.indexOf(tab) + by) }

    fun remove(tab: Tab) {
        if (!tab.private && !tab.agent && Urls.isWeb(tab.url)) {
            tab.web?.let { web -> tab.state = Bundle().also { web.saveState(it) }.takeIf { !it.isEmpty } }
            tab.trying = null
            tab.made = null
            tab.fromApp = false
            closed += Closed(tab, all.indexOf(tab), groups.find { it.id == tab.group }, active === tab, step)
            while (closed.size > 25 && closed.first().step != step) closed.removeAt(0)
        }
        picture(tab) // for when it comes back
        all -= tab
        if (active === tab) active = null
        File(states, "${tab.id}").delete()
        File(pictures, "${tab.id}").delete()
        tidyGroups()
        save()
    }

    /** Takes back closing |those|, which were closed in this order. */
    fun bringBack(those: List<Closed>) {
        for (one in those.asReversed()) {
            val tab = one.tab
            all.add(one.at.coerceIn(0, all.size), tab)
            tab.progress = 100
            if (tab.thumbnail.isNotEmpty()) setPicture(tab, android.util.Base64.decode(tab.thumbnail.substringAfter(','), 0))
            // Its group may be gone, and its number may be that of a new one.
            val now = groups.find { it.id == tab.group }
            if (one.group == null || now != null && now !== one.group) tab.group = 0
            else if (now == null) groups += one.group
        }
        save()
    }

    fun tidyGroups() = groups.removeAll { g -> all.none { it.group == g.id } }

    fun group(name: String, color: String): Group {
        val group = Group((groups.maxOfOrNull { it.id } ?: 0) + 1, name, color)
        groups += group
        return group
    }

    /** Frees the pages unused for longest, but none that plays or was typed into just now. */
    fun sleep(keep: Int) {
        val awake = all.filter { it.web != null && it !== active && !it.agent }
        for (tab in awake.sortedBy { it.used }.take((awake.size + 1 - keep).coerceAtLeast(0))) {
            // The page that waits for the answer of a popup, such as a payment.
            if (all.any { it.popup && it.opener == tab.id }) continue
            if (tab.isPlaying || System.currentTimeMillis() - tab.used < 5000) continue
            tab.state = Bundle().also { tab.web?.saveState(it) }.takeIf { !it.isEmpty }
            app.discard(tab)
        }
    }

    // Private tabs are in no file.
    fun save() {
        val kept = all.filter { !it.private && !it.agent }
        for (tab in kept) {
            val file = File(states, "${tab.id}")
            val state = tab.web?.let { web -> Bundle().also { web.saveState(it) } } ?: tab.state.takeIf { !file.exists() } ?: continue
            if (state.isEmpty) continue
            val parcel = Parcel.obtain()
            state.writeToParcel(parcel, 0)
            val bytes = parcel.marshall()
            parcel.recycle()
            if (bytes.size < 2_000_000) try { file.writeBytes(bytes) } catch (_: Exception) {}
        }
        app.data.write("thuthi-tabs.json", JSONObject()
            .put("active", active?.takeIf { it in kept }?.id ?: 0)
            .put("groups", JSONArray(groups.map { JSONObject().put("id", it.id).put("name", it.name).put("color", it.color) }))
            .put("tabs", JSONArray(kept.map {
                JSONObject().put("id", it.id).put("url", it.url).put("title", it.title).put("icon", it.icon)
                    .put("group", it.group).put("desktop", it.desktop)
                    .put("opener", it.opener).put("muted", it.muted).put("phoneHost", it.phoneHost)
            })).toString())
    }

    fun load(restore: Boolean) {
        val o = try {
            JSONObject(File(app.filesDir, "thuthi-tabs.json").readText())
        } catch (_: Exception) {
            JSONObject()
        }
        if (restore) {
            for (g in o.optJSONArray("groups").objects()) groups += Group(g.getInt("id"), g.optString("name"), g.optString("color"))
            for (t in o.optJSONArray("tabs").objects()) {
                val tab = Tab(t.getInt("id"), false)
                tab.url = t.optString("url").ifEmpty { Urls.NEW_TAB }
                tab.title = t.optString("title")
                tab.icon = t.optString("icon")
                tab.group = t.optInt("group")
                tab.desktop = t.optBoolean("desktop")
                tab.opener = t.optInt("opener")
                tab.muted = t.optBoolean("muted")
                tab.phoneHost = t.optString("phoneHost")
                tab.state = state(tab.id)
                all += tab
            }
            nextId = (all.maxOfOrNull { it.id } ?: 0) + 1
            active = all.find { it.id == o.optInt("active") } ?: all.lastOrNull()
        }
        for (folder in listOf(states, pictures)) folder.listFiles()?.forEach { file -> if (all.none { "${it.id}" == file.name }) file.delete() }
    }

    private fun state(id: Int): Bundle? {
        val file = File(states, "$id")
        if (!file.exists()) return null
        val parcel = Parcel.obtain()
        return try {
            val bytes = file.readBytes()
            parcel.unmarshall(bytes, 0, bytes.size)
            parcel.setDataPosition(0)
            Bundle.CREATOR.createFromParcel(parcel).also { it.keySet() }
        } catch (_: Exception) { // written by another version of Android
            null
        } finally {
            parcel.recycle()
        }
    }

    companion object {
        const val AWAKE = 8

        fun shown(all: List<Tab>, groups: List<Group>, private: Boolean): List<Tab> {
            val same = all.filter { it.private == private }
            return groups.flatMap { g -> same.filter { it.group == g.id } } + same.filter { tab -> groups.none { it.id == tab.group } }
        }
    }
}
