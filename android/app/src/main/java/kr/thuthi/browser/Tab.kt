package kr.thuthi.browser

import android.os.Bundle
import android.webkit.WebView
import androidx.webkit.JavaScriptReplyProxy
import androidx.webkit.ScriptHandler

/** A tab. Its page exists only while |web| does; the rest is enough to bring it back. */
class Tab(val id: Int, val private: Boolean) {
    class MadeLogin(val origin: String, val user: String, val password: String)

    var url = Urls.NEW_TAB
    var title = ""
    var icon = "" // data: URL
    var thumbnail = "" // data: URL
    var group = 0
    var opener = 0 // the tab to return to
    var fromApp = false // opened by another app: back leads there
    var used = 0L

    /** Driven by a computer (scripts/android-agents.mjs): drawn even behind another tab, never saved. */
    var agent = false

    var web: WebView? = null
    var state: Bundle? = null
    var script: ScriptHandler? = null // inject.js, which knows how large pages are
    var sized = ""
    var progress = 100
    var problem = "" // why the page could not be loaded
    var muted = false
    var desktop = false
    var secure = false

    // What page.js tells, for the page that is there now.
    val frames = mutableListOf<JavaScriptReplyProxy>()
    var main: JavaScriptReplyProxy? = null
    val audible = HashMap<JavaScriptReplyProxy, Int>()
    var language = ""
    var translated = ""
    var loginFrame: JavaScriptReplyProxy? = null
    var loginOrigin = ""
    var trying: MadeLogin? = null
    var made: MadeLogin? = null
    var lastUser = ""

    val isNew get() = url.startsWith(Urls.NEW_TAB)
    val isPlaying get() = audible.values.any { it > 0 }

    fun newPage() {
        frames.clear()
        audible.clear()
        main = null
        language = ""
        translated = ""
        loginFrame = null
        loginOrigin = ""
    }
}

class Group(val id: Int, var name: String, var color: String)
