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
    val closed = mutableListOf<String>()
    var active: Tab? = null
    private var nextId = 1
    private val states = File(app.filesDir, "tabs").apply { mkdirs() }

    fun add(private: Boolean, opener: Tab?): Tab {
        val tab = Tab(nextId++, private)
        tab.opener = opener?.id ?: 0
        tab.agent = opener?.agent == true
        // Next to where it came from, after the others from there.
        val at = opener?.let { o -> all.indexOfLast { it === o || it.opener == o.id } } ?: -1
        if (at < 0) all += tab else all.add(at + 1, tab)
        return tab
    }

    /** The tab to show when |tab| is closed: the one it came from, else its neighbour. */
    fun afterClosing(tab: Tab): Tab? {
        all.find { it.id == tab.opener }?.let { return it }
        val same = all.filter { it.private == tab.private }
        val at = same.indexOf(tab)
        return same.getOrNull(at + 1) ?: same.getOrNull(at - 1) ?: all.lastOrNull { it !== tab }
    }

    fun remove(tab: Tab) {
        all -= tab
        if (active === tab) active = null
        if (!tab.private && !tab.agent && Urls.isWeb(tab.url)) {
            closed += tab.url
            if (closed.size > 25) closed.removeAt(0)
        }
        File(states, "${tab.id}").delete()
        tidyGroups()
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
            if (tab.isPlaying || System.currentTimeMillis() - tab.used < 5000) continue
            tab.state = Bundle().also { tab.web?.saveState(it) }.takeIf { !it.isEmpty }
            app.discard(tab)
        }
    }

    // Private tabs are in no file.
    fun save() {
        val kept = all.filter { !it.private && !it.agent }
        for (tab in kept) {
            val web = tab.web ?: continue
            val state = Bundle()
            web.saveState(state)
            if (state.isEmpty) continue
            val parcel = Parcel.obtain()
            state.writeToParcel(parcel, 0)
            val bytes = parcel.marshall()
            parcel.recycle()
            if (bytes.size < 2_000_000) try { File(states, "${tab.id}").writeBytes(bytes) } catch (_: Exception) {}
        }
        app.data.write("thuthi-tabs.json", JSONObject()
            .put("active", active?.takeIf { it in kept }?.id ?: 0)
            .put("groups", JSONArray(groups.map { JSONObject().put("id", it.id).put("name", it.name).put("color", it.color) }))
            .put("tabs", JSONArray(kept.map {
                JSONObject().put("id", it.id).put("url", it.url).put("title", it.title).put("icon", it.icon)
                    .put("group", it.group).put("desktop", it.desktop)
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
                tab.state = state(tab.id)
                all += tab
            }
            nextId = (all.maxOfOrNull { it.id } ?: 0) + 1
            active = all.find { it.id == o.optInt("active") } ?: all.lastOrNull()
        }
        states.listFiles()?.forEach { file -> if (all.none { "${it.id}" == file.name }) file.delete() }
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
    }
}
