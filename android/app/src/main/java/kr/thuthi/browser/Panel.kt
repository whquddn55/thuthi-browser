package kr.thuthi.browser

import android.annotation.SuppressLint
import android.net.Uri
import android.view.MotionEvent
import android.view.View
import android.webkit.JavascriptInterface
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.FrameLayout
import org.json.JSONArray
import org.json.JSONObject
import java.io.ByteArrayInputStream
import java.util.concurrent.FutureTask
import java.util.concurrent.TimeUnit

/**
 * Menu, tabs, favorites, settings and passwords: one page of ours
 * (ui/mobile/panel.html) over the window. It never loads anything else, which
 * is why it alone may call the app.
 */
class Panel(private val app: MainActivity) {
    /** Moves out of the way for a moment after it was closed, and is in nobody's way by then. */
    private var leaving = false
    val view: WebView = object : WebView(app.pageContext) {
        override fun dispatchTouchEvent(event: MotionEvent) = !leaving && super.dispatchTouchEvent(event)
    }
    /** Nothing behind it can be seen, or nearly. */
    val covers get() = isOpen || leaving
    private val gone = Runnable {
        leaving = false
        view.visibility = View.INVISIBLE
        app.hideFromScreenshots(false)
    }
    var isOpen = false
        private set
    private var suggesting = false
    private var loaded = false
    private var waiting: String? = null

    init {
        setUp()
    }

    @SuppressLint("SetJavaScriptEnabled", "AddJavascriptInterface")
    private fun setUp() {
        view.settings.javaScriptEnabled = true
        view.settings.useWideViewPort = true // the page says how large it is
        view.settings.textZoom = 100 // and not the phone, or its letters alone would be larger
        view.settings.allowFileAccess = false
        view.settings.allowContentAccess = false
        view.setBackgroundColor(0)
        view.overScrollMode = View.OVER_SCROLL_NEVER
        // The password of the vault is not for the password manager of the phone.
        view.importantForAutofill = View.IMPORTANT_FOR_AUTOFILL_NO_EXCLUDE_DESCENDANTS
        view.visibility = View.INVISIBLE
        // Fields keep theirs, for pasting. Elsewhere it ends as a tap, see panel.js.
        view.setOnLongClickListener { view.hitTestResult.type != WebView.HitTestResult.EDIT_TEXT_TYPE }
        view.isHapticFeedbackEnabled = false
        view.addJavascriptInterface(Calls(), "thbApp")
        view.webViewClient = object : WebViewClient() {
            override fun shouldInterceptRequest(view: WebView, request: WebResourceRequest): WebResourceResponse {
                val name = request.url.path.orEmpty().removePrefix("/")
                val type = mapOf("panel.html" to "text/html", "tokens.css" to "text/css", "mobile.css" to "text/css", "panel.js" to "text/javascript")[name]
                if (type == null || request.url.host != Uri.parse(Urls.OWN).host) {
                    return WebResourceResponse("text/plain", "utf-8", 403, "Forbidden", emptyMap(), ByteArrayInputStream(ByteArray(0)))
                }
                return WebResourceResponse(type, "utf-8", 200, "OK", mapOf("Cache-Control" to "no-store",
                    "Content-Security-Policy" to "default-src 'none'; img-src data:; style-src 'self' 'unsafe-inline'; script-src 'self'"),
                    ByteArrayInputStream(app.pages.asset(name).toByteArray()))
            }

            override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest) = true

            override fun onPageFinished(view: WebView, url: String) {
                loaded = true
                push()
                waiting?.let { run(it) }
                waiting = null
            }

            override fun onRenderProcessGone(view: WebView, detail: android.webkit.RenderProcessGoneDetail): Boolean {
                // Pages and panels may share a process; the tabs look after themselves.
                app.replacePanel()
                return true
            }
        }
        view.loadUrl(Urls.OWN + "panel.html")
    }

    private fun run(script: String) {
        if (loaded) view.evaluateJavascript(script, null) else waiting = script
    }

    // ---- showing it

    fun show(what: String, argument: String = "") {
        stay()
        suggesting = false
        isOpen = true
        place(0, 0)
        app.hideKeyboard()
        view.visibility = View.VISIBLE
        view.isFocusableInTouchMode = true
        view.requestFocus()
        app.coverWindow(true)
        push(true)
        run("thbShow(${JSONObject.quote(what)}, ${JSONObject.quote(argument)})")
    }

    private fun stay() {
        if (!leaving) return
        view.removeCallbacks(gone)
        gone.run()
    }

    fun suggest(typed: String) {
        stay()
        suggesting = true
        isOpen = false
        // Without the focus the address bar would take the suggestions away before the tap on one counts.
        view.isFocusable = false
        placeSuggestions()
        view.visibility = View.VISIBLE
        tell(typed, app.words.of(typed.trim()) { if (suggesting) tell(typed, it) })
    }

    private fun tell(typed: String, words: List<String>) {
        val o = JSONObject().put("typed", typed).put("items", suggestions(typed.trim())).put("words", JSONArray(words))
            .put("copied", if (typed.isBlank()) app.copied() else "")
        run("thbSuggest($o)")
    }

    fun placeSuggestions() {
        if (suggesting) app.content.post { if (suggesting) app.contentArea().let { place(it.top, it.bottom) } }
    }

    private fun place(top: Int, bottom: Int) {
        val at = view.layoutParams as? FrameLayout.LayoutParams ?: return
        if (at.topMargin == top && at.bottomMargin == bottom) return
        at.topMargin = top
        at.bottomMargin = bottom
        view.layoutParams = at
    }

    fun endSuggestions() {
        if (suggesting) close()
    }

    fun close() {
        if (!isOpen && !suggesting) return
        app.nearby.setLooking(false)
        val had = view.hasFocus()
        val moves = isOpen && android.animation.ValueAnimator.areAnimatorsEnabled()
        isOpen = false
        suggesting = false
        app.words.forget()
        app.linkMenu = null
        leaving = true
        if (moves) view.postDelayed(gone, LEAVING) else gone.run()
        app.coverWindow(false)
        run("thbHide()")
        if (had) app.tabs.active?.web?.requestFocus()
    }

    /** The notice of the window lies behind the panel. */
    fun say(text: String) = run("thbSay(${JSONObject.quote(text)})")

    fun back() = view.evaluateJavascript("thbBack()") { if (it != "true") close() }

    fun push(always: Boolean = false) {
        if (isOpen || always) run("thbState(${state()})")
    }

    private fun suggestions(typed: String): JSONArray {
        val out = JSONArray()
        // Room for what the search engine suggests, from the start, so that nothing jumps when it comes.
        val most = if (app.words.wanted(typed)) 4 else 15
        val seen = mutableSetOf<String>()
        fun add(kind: String, title: String, url: String, icon: String = "", id: Int = 0) {
            if (out.length() < most && seen.add(url)) {
                out.put(JSONObject().put("kind", kind).put("title", title).put("url", url).put("icon", icon).put("id", id))
            }
        }
        if (typed.isEmpty()) {
            app.data.history.asSequence().distinctBy { it.url }.take(8).forEach { add("history", it.title, it.url) }
            return out
        }
        val words = typed.lowercase().split(' ').filter { it.isNotEmpty() }
        fun fits(title: String, url: String): Boolean {
            val text = "$title $url".lowercase()
            return words.all { it in text }
        }
        val private = app.tabs.active?.private == true
        app.tabs.all.filter { it.private == private && it !== app.tabs.active && Urls.isWeb(it.url) && fits(it.title, it.url) }
            .take(3).forEach { add("tab", it.title, it.url, it.icon, it.id) }
        app.data.favorites.filter { !it.folder && fits(it.title, it.url) }.take(4).forEach { add("favorite", it.title, it.url, it.icon) }
        app.data.history.asSequence().filter { fits(it.title, it.url) }.distinctBy { it.url }.take(8).forEach { add("history", it.title, it.url) }
        return out
    }

    private fun state(): JSONObject {
        val tabs = app.tabs
        val tab = tabs.active
        val origin = Urls.origin(tab?.url)
        return JSONObject()
            .put("dark", app.dark)
            .put("settings", app.data.settings)
            .put("tabs", JSONArray(tabs.all.map {
                JSONObject().put("id", it.id).put("title", it.title).put("url", it.url).put("icon", it.icon).put("group", it.group)
                    .put("private", it.private).put("active", it === tab).put("muted", it.muted).put("playing", it.isPlaying)
            }))
            .put("groups", JSONArray(tabs.groups.map { JSONObject().put("id", it.id).put("name", it.name).put("color", it.color) }))
            .put("page", JSONObject().put("url", tab?.url.orEmpty()).put("title", tab?.title.orEmpty()).put("web", Urls.isWeb(tab?.url))
                .put("origin", origin).put("secure", tab?.secure == true).put("private", tab?.private == true)
                .put("desktop", tab?.desktop == true).put("muted", tab?.muted == true)
                .put("language", tab?.language.orEmpty()).put("translated", tab?.translated.orEmpty())
                .put("favorite", tab?.let { app.data.favoriteOf(it.url)?.id } ?: 0)
                .put("permissions", app.data.permissions[origin] ?: JSONObject()))
            .put("logins", JSONArray(tab?.let { t -> app.vault.loginsFor(t.loginOrigin).map { it.user } } ?: emptyList<String>()))
            .put("vault", JSONObject().put("state", app.vault.state).put("busy", app.vault.busy).put("damaged", app.vault.damaged))
            .put("downloads", app.downloads.json())
            .put("workspaces", app.data.workspacesJson())
            .put("canBePrivate", app.canBePrivate)
            .put("link", app.link.json())
            .put("nearby", app.nearby.json())
            .put("mostButtons", Toolbar.MOST)
            .put("buttons", JSONObject().apply { for ((id, b) in Toolbar.BUTTONS) put(id, JSONObject().put("icon", b.icon).put("label", b.label)) })
            .put("isDefault", app.isDefault)
            .put("version", BuildConfig.VERSION_NAME)
            .put("update", app.updater.json())
            .put("engine", app.engine())
            .put("closed", tabs.closed.size)
    }

    // ---- what the page asks for

    private inner class Calls {
        /** Runs on a thread of the WebView; the work belongs on the main one. */
        @JavascriptInterface
        fun call(op: String, argument: String): String {
            val task = FutureTask { perform(op, JSONObject(argument)) }
            app.runOnUiThread(task)
            return try {
                (task.get(10, TimeUnit.SECONDS) ?: JSONObject()).toString()
            } catch (_: Exception) {
                "{}"
            }
        }
    }

    private fun result(number: Int, ok: Boolean, message: String = "") {
        push(true) // what comes next depends on it
        run("thbResult($number, $ok, ${JSONObject.quote(message)})")
    }

    private fun perform(op: String, a: JSONObject): Any? {
        val tabs = app.tabs
        val tab = tabs.active
        val data = app.data
        val id = a.optInt("id")
        fun chosen() = tabs.all.find { it.id == id }
        when (op) {
            "close" -> close()
            "open" -> tab?.let { app.openTyped(it, a.getString("url")) }
            "openNew" -> { close(); app.select(app.newTab(a.getString("url"), a.optBoolean("private"))) }
            "edit" -> return JSONObject().put("done", app.editAddress(a.getString("text")))

            "thumbnails" -> return JSONObject().apply { tabs.all.forEach { put("${it.id}", tabs.picture(it)) } }
            "select" -> chosen()?.let { close(); app.select(it) }
            "closeTab" -> return closed(listOfNotNull(chosen()))
            "closeAll" -> return closed(tabs.all.filter { it.private == a.optBoolean("private") })
            "closeOthers" -> chosen()?.let { kept ->
                return closed(tabs.all.filter { it !== kept && it.private == kept.private }).also { app.select(kept) }
            }
            "undoClose" -> app.undoClose()
            "pages" -> return tab?.web?.copyBackForwardList()?.let { list ->
                JSONObject().put("at", list.currentIndex).put("items", JSONArray((0 until list.size).map(list::getItemAtIndex).map {
                    JSONObject().put("url", Urls.failed(it.url) ?: it.url).put("title", it.title)
                        .put("icon", it.favicon?.let { icon -> Images.dataUrl(icon, 32) }.orEmpty())
                }))
            }
            "jump" -> { close(); tab?.web?.let { it.goBackOrForward(a.getInt("to") - it.copyBackForwardList().currentIndex) } }
            "newTab" -> { close(); app.select(app.newTab(Urls.NEW_TAB, a.optBoolean("private") && app.canBePrivate)) }
            "reopen" -> { close(); app.reopen() }
            "duplicate" -> chosen()?.let { close(); app.select(app.newTab(it.url, it.private, it)) }
            "mute" -> chosen()?.let { it.muted = !it.muted; it.web?.let { web -> app.pages.applySettings(chosen()!!, web) } }
            "group" -> chosen()?.let {
                it.group = when (val to = a.optInt("group")) {
                    -1 -> tabs.group(a.optString("name").take(40), a.optString("color")).id
                    else -> to
                }
                tabs.tidyGroups()
                tabs.save()
            }
            "groupUpdate" -> tabs.groups.find { it.id == id }?.let { it.name = a.optString("name").take(40); it.color = a.optString("color"); tabs.save() }
            "ungroup" -> { tabs.all.filter { it.group == id }.forEach { it.group = 0 }; tabs.tidyGroups(); tabs.save() }
            "groupClose" -> return closed(tabs.all.filter { it.group == id })

            "favorite" -> tab?.takeIf { Urls.isWeb(it.url) }?.let(app::toggleFavorite)
            "favorites" -> return JSONObject().put("items", data.favoritesJson())
            "updateFavorite" -> data.updateFavorite(id, a.optString("title"), a.optString("url"), a.optInt("parent"))
            "addFolder" -> data.addFolder(a.optString("title"), a.optInt("parent"))
            "moveFavorite" -> data.moveFavorite(id, a.optBoolean("down"))
            "removeFavorite" -> data.removeFavorite(id)
            "importFavorites" -> app.chooseFile { uri ->
                val text = read(uri, 64 shl 20)
                val items = text?.let(Bookmarks::read).orEmpty()
                app.notice(if (items.isEmpty()) "즐겨찾기가 들어 있는 파일이 아닙니다" else "즐겨찾기 ${data.importFavorites(items)}개를 가져왔습니다")
                app.startChanged()
                refresh()
            }
            "exportFavorites" -> app.chooseWhere("favorites.html", "text/html") { write(it, Bookmarks.write(data.favorites)) }

            "linkMenu" -> return app.linkMenu?.let { menu ->
                JSONObject().put("title", menu.title).put("link", menu.link).put("picture", menu.picture).put("choices", JSONArray(menu.choices.map {
                    JSONObject().put("icon", it.icon).put("label", it.label)
                }))
            }
            "linkDo" -> app.linkMenu?.choices?.getOrNull(id)?.let { close(); it.run() }
            "openCopied" -> tab?.let { close(); app.openCopied(it) }

            "shortcuts" -> return JSONObject().put("items", data.shortcutsJson()).put("most", UserData.MOST_SHORTCUTS).put("usual", data.shortcuts == UserData.USUAL)
            "setShortcut" -> return JSONObject().put("done", data.setShortcut(a.getInt("at"), a.getString("title"), a.getString("url").trim())).also { app.startChanged() }
            "removeShortcut" -> { data.removeShortcut(a.getInt("at")); app.startChanged() }
            "orderShortcuts" -> a.getJSONArray("order").let { o -> data.orderShortcuts((0 until o.length()).map(o::getInt)); app.startChanged() }
            "usualShortcuts" -> { data.usualShortcuts(); app.startChanged() }

            "history" -> {
                val words = a.optString("search").lowercase().split(' ').filter { it.isNotEmpty() }
                return JSONObject().put("items", JSONArray(data.history.asSequence()
                    .filter { v -> words.all { it in "${v.title} ${v.url}".lowercase() } }.take(300).map(data::visitJson).toList()))
            }
            "forget" -> data.forget(a.getString("url"), a.getLong("time"))
            "clearData" -> {
                val what = a.getJSONArray("what")
                val since = a.optLong("since")
                close() // or what it says goes away with the panel
                app.clearData((0 until what.length()).map { what.getString(it) }.toSet(), since)
            }

            "downloads" -> return JSONObject().put("running", app.downloads.refresh()).put("items", app.downloads.json())
            "openDownload" -> app.downloads.open(id)
            "cancelDownload" -> app.downloads.cancel(id)
            "clearDownloads" -> app.downloads.clear()

            "find" -> { close(); app.openFind() }
            "share" -> tab?.let { close(); app.share(it.url, it.title) }
            "copyUrl" -> tab?.let { close(); app.copy(it.url) }
            "print" -> tab?.let { close(); app.print(it) }
            "addToHome" -> tab?.let { close(); app.addToHome(it) }
            "desktop" -> tab?.let { close(); app.toggleDesktop(it) }
            "translate" -> tab?.let { close(); app.translate(it, a.getString("from"), a.getString("to")) }
            "original" -> tab?.let { close(); app.showOriginal(it) }

            "permission" -> {
                data.setPermission(a.getString("origin"), a.getString("what"), if (a.isNull("allowed")) null else a.getBoolean("allowed"))
            }
            "clearSite" -> { close(); app.clearSite(a.getString("origin")) }

            "set" -> if (data.set(a.getString("key"), a.get("value"))) app.applySetting(a.getString("key"))
            "becomeDefault" -> app.becomeDefault()

            "saveWorkspace" -> data.addWorkspace(a.optString("name"), tabs.all.filter { !it.private && Urls.isWeb(it.url) }.map { it.url })
            "openWorkspace" -> data.workspaces.find { it.id == id }?.let { w ->
                close()
                val opened = w.urls.map { url -> tabs.add(false, null).also { it.url = url; it.title = Urls.display(url) } }
                opened.firstOrNull()?.let(app::select)
            }
            "removeWorkspace" -> data.removeWorkspace(id)

            "linkEnd" -> {
                if (app.link.linked) data.set("linkComputer", false) // or it would be back in a moment
                app.link.end(true)
            }
            "linkLook" -> { app.nearby.setLooking(true); app.link.retry() }
            "linkAuto" -> {
                data.set("linkComputer", !data.flag("linkComputer"))
                app.nearby.update()
            }
            "openTailscale" -> app.openTailscale()
            "updateCheck" -> app.updater.look(true)
            "updateInstall" -> app.updater.install()
            "updateNotes" -> app.updater.next?.let { next -> close(); app.select(app.newTab(next.page, false)) }
            "linkAsk" -> app.link.askForTabs()
            "linkLogins" -> app.link.setSyncLogins(!app.link.syncLogins)
            "linkFavorites" -> app.link.setSyncFavorites(!app.link.syncFavorites)
            "linkSend" -> tab?.takeIf { !it.private }?.let { close(); app.sendToComputer(it.url, it.title) }
            "linkVault" -> app.link.takeVault()
            "linkDropVault" -> app.link.dropVault()

            // For scripts/android-agents.mjs, which gets here over the debugging socket.
            "agentTab", "agentTabs", "agentClose" -> return agent(op, a)

            else -> return vault(op, a, tab)
        }
        if (op in FAVORITES) app.startChanged()
        app.changed()
        return null
    }

    /** How many of them can be brought back. */
    private fun closed(those: List<Tab>): JSONObject = JSONObject().put("undo", app.closeTabs(those)).also { app.changed() }

    private fun agent(op: String, a: JSONObject): Any? {
        if (!app.data.flag("remote")) return JSONObject().put("off", true)
        val tabs = app.tabs
        when (op) {
            "agentTab" -> {
                val group = tabs.groups.find { it.id == a.optInt("group") }
                    ?: tabs.group(a.optString("name").take(40), a.optString("color"))
                return JSONObject().put("id", app.agentTab(a.getString("url"), group.id).id).put("group", group.id)
            }
            "agentClose" -> tabs.all.find { it.id == a.optInt("id") && it.agent }?.let(app::closeTab)
        }
        return JSONObject().put("tabs", JSONArray(tabs.all.filter { it.agent }.map {
            JSONObject().put("id", it.id).put("url", it.web?.url ?: it.url).put("title", it.title).put("opener", it.opener)
                .put("group", it.group).put("active", it === tabs.active)
        }))
    }

    // The file and its passwords. Nothing of it goes into the state or a log.
    private fun vault(op: String, a: JSONObject, tab: Tab?): Any? {
        val vault = app.vault
        val number = a.optInt("number")
        if (app.data.flag("remote")) {
            if (number > 0) result(number, false, "컴퓨터에서 조종하는 동안에는 쓸 수 없습니다")
            return null
        }
        when (op) {
            // The page may still be drawing when the panel is closed already.
            "secret" -> if (isOpen) app.hideFromScreenshots(true)
            "vaultCreate" -> {
                val weak = Vault.weakness(a.getString("password"))
                if (weak != null) result(number, false, weak)
                else vault.create(a.getString("password")) { result(number, it, if (it) "" else "금고를 만들지 못했습니다") }
            }
            "vaultUnlock" -> vault.unlock(a.getString("password")) { result(number, it, if (it) "" else "비밀번호가 맞지 않습니다") }
            "vaultChange" -> {
                val weak = Vault.weakness(a.getString("new"))
                if (weak != null) result(number, false, weak)
                else vault.changePassword(a.getString("password"), a.getString("new")) { result(number, it, if (it) "" else "비밀번호가 맞지 않습니다") }
            }
            "vaultLock" -> vault.lock()
            "vaultDestroy" -> vault.destroy()
            "vaultLogins" -> return JSONObject().put("logins", JSONArray(if (!vault.isOpen) emptyList() else vault.logins.sortedBy { Urls.host(it.origin) }.map {
                JSONObject().put("origin", it.origin).put("user", it.user)
            })).put("never", JSONArray(vault.never))
            // Looking at one takes the password of the vault again.
            "vaultPassword" -> return JSONObject().put("password", if (vault.justVerified) vault.password(a.getString("origin"), a.getString("user")) else null)
            "vaultCopy" -> {
                val password = if (vault.justVerified) vault.password(a.getString("origin"), a.getString("user")) else null
                if (password != null) app.copy(password, true)
                return JSONObject().put("done", password != null)
            }
            "vaultRemove" -> vault.remove(a.getString("origin"), a.getString("user"))
            "vaultAskAgain" -> vault.setNever(a.getString("origin"), false)
            "vaultExport" -> vault.exported()?.let { text -> app.chooseWhere("thuthi-vault.json", "application/json") { write(it, text) } }
            "vaultImport" -> app.chooseFile { uri ->
                val fine = read(uri, 16 shl 20)?.let(vault::adopt) == true
                app.notice(if (fine) "금고를 가져왔습니다. 만들 때 쓴 비밀번호로 여세요" else "금고 파일이 아니거나 이미 금고가 있습니다")
            }
            "passwordsImport" -> app.chooseFile { uri ->
                val entries = read(uri, 16 shl 20)?.let(PasswordFile::read).orEmpty()
                val count = vault.saveAll(entries)
                app.notice(when {
                    !vault.isOpen -> "금고가 잠겨서 가져오지 못했습니다. 금고를 열고 다시 해 주세요"
                    entries.isEmpty() -> "비밀번호가 들어 있는 파일이 아닙니다"
                    count == null -> "비밀번호를 저장하지 못했습니다"
                    else -> "비밀번호 ${count}개를 가져왔습니다. 그 파일에는 비밀번호가 그대로 적혀 있으니 지우세요"
                })
                push(true)
            }
            "vaultFill" -> tab?.let { close(); app.fill(it, a.getString("user")) }
            "vaultSave" -> tab?.let { close(); app.saveLogin(it) }
        }
        return null
    }

    private fun refresh() = run("thbRefresh()")

    private fun read(uri: Uri, most: Int): String? = try {
        app.contentResolver.openInputStream(uri)?.use { input ->
            val out = java.io.ByteArrayOutputStream()
            val buffer = ByteArray(64 * 1024)
            while (true) {
                val n = input.read(buffer)
                if (n < 0) break
                out.write(buffer, 0, n)
                if (out.size() > most) return null
            }
            out.toByteArray().decodeToString()
        }
    } catch (_: Exception) {
        null
    }

    private fun write(uri: Uri, text: String) {
        val fine = try {
            app.contentResolver.openOutputStream(uri, "wt")!!.use { it.write(text.toByteArray()) }
            true
        } catch (_: Exception) {
            false
        }
        app.notice(if (fine) "파일로 저장했습니다" else "파일을 저장하지 못했습니다")
    }

    private companion object {
        val FAVORITES = setOf("updateFavorite", "removeFavorite", "moveFavorite")
        const val LEAVING = 170L // as long as it takes in panel.html
    }
}
