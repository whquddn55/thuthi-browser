package kr.thuthi.browser

import android.annotation.SuppressLint
import android.content.Intent
import android.graphics.Bitmap
import android.net.Uri
import android.net.http.SslError
import android.os.Message
import android.view.View
import android.webkit.CookieManager
import android.webkit.GeolocationPermissions
import android.webkit.HttpAuthHandler
import android.webkit.JsResult
import android.webkit.PermissionRequest
import android.webkit.RenderProcessGoneDetail
import android.webkit.SslErrorHandler
import android.webkit.ValueCallback
import android.webkit.WebChromeClient
import android.webkit.WebResourceError
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import androidx.webkit.JavaScriptReplyProxy
import androidx.webkit.ProfileStore
import androidx.webkit.UserAgentMetadata
import androidx.webkit.WebSettingsCompat
import androidx.webkit.WebViewCompat
import androidx.webkit.WebViewFeature
import org.json.JSONArray
import org.json.JSONObject
import java.io.ByteArrayInputStream

/** Makes the WebViews of the tabs and answers what their pages ask for. */
class Pages(private val app: MainActivity) {
    private val pageScript by lazy {
        // inject.js ends in an open bracket for the function that page.js is.
        val page = asset("page.js").trim().removeSuffix(";")
        asset("inject.js").trim() + page
    }

    fun asset(name: String) = app.assets.open(name).use { it.readBytes().decodeToString() }

    // ---- making one

    @SuppressLint("SetJavaScriptEnabled")
    fun create(tab: Tab): WebView {
        val web = PageView(app.pageContext, app.pull)
        // First of all: nothing may have been loaded before.
        if (tab.private) WebViewCompat.setProfile(web, PRIVATE)
        val s = web.settings
        s.javaScriptEnabled = true
        s.domStorageEnabled = true
        @Suppress("DEPRECATION")
        s.databaseEnabled = true
        s.setSupportMultipleWindows(true)
        s.setSupportZoom(true)
        s.builtInZoomControls = true
        s.displayZoomControls = false
        s.loadWithOverviewMode = true
        s.useWideViewPort = true
        s.mediaPlaybackRequiresUserGesture = true
        s.mixedContentMode = WebSettings.MIXED_CONTENT_COMPATIBILITY_MODE
        s.allowFileAccess = false
        s.allowContentAccess = false
        cookies(tab).setAcceptThirdPartyCookies(web, true)

        if (WebViewFeature.isFeatureSupported(WebViewFeature.WEB_MESSAGE_LISTENER) &&
            WebViewFeature.isFeatureSupported(WebViewFeature.DOCUMENT_START_SCRIPT)
        ) {
            WebViewCompat.addWebMessageListener(web, "thbPage", setOf("*")) { _, message, origin, isMain, reply ->
                val text = message.data ?: return@addWebMessageListener
                val o = try {
                    JSONObject(text)
                } catch (_: Exception) {
                    return@addWebMessageListener
                }
                onMessage(tab, o.optString("kind"), o.optString("value"), Urls.origin(origin.toString()), isMain, reply)
            }
            tab.script = null
            tab.sized = ""
        }
        applySettings(tab, web)
        web.webViewClient = Client(tab)
        web.webChromeClient = Chrome(tab)
        web.setDownloadListener { url, agent, disposition, type, _ ->
            app.downloads.start(tab, url, agent, disposition, type)
            app.stayed(tab, true)
        }
        web.setFindListener { at, count, done -> if (done) app.showFound(tab, at, count) }
        web.setOnLongClickListener { app.showLinkMenu(tab, web) }
        web.isFocusableInTouchMode = true
        return web
    }

    fun cookies(tab: Tab): CookieManager =
        if (tab.private) ProfileStore.getInstance().getOrCreateProfile(PRIVATE).cookieManager
        else CookieManager.getInstance()

    // What this browser calls itself: a Chromium browser, which it is. The words
    // WebView adds stand for a page inside of another app, and get refused.
    val phoneAgent by lazy {
        WebSettings.getDefaultUserAgent(app).replace("; wv", "").replace(Regex(" Version/[\\d.]+"), "")
            .replace(Regex("\\(Linux; [^)]*\\)"), "(Linux; Android 10; K)")
            .replace(Regex("Chrome/(\\d+)[\\d.]*"), "Chrome/$1.0.0.0")
    }

    fun applySettings(tab: Tab, web: WebView) {
        val s = web.settings
        val desktop = tab.desktop
        val agent = if (!desktop) phoneAgent
            else phoneAgent.replace("(Linux; Android 10; K)", "(X11; Linux x86_64)").replace(" Mobile", "")
        if (s.userAgentString != agent) {
            s.userAgentString = agent
            if (WebViewFeature.isFeatureSupported(WebViewFeature.USER_AGENT_METADATA)) {
                val full = Regex("Chrome/([\\d.]+)").find(WebSettings.getDefaultUserAgent(app))?.groupValues?.get(1) ?: "0"
                fun brand(name: String, version: String) = UserAgentMetadata.BrandVersion.Builder()
                    .setBrand(name).setMajorVersion(version.substringBefore('.')).setFullVersion(version).build()
                WebSettingsCompat.setUserAgentMetadata(s, UserAgentMetadata.Builder()
                    .setBrandVersionList(listOf(brand("Not/A)Brand", "99.0.0.0"), brand("Chromium", full),
                        brand("thuthi-browser", BuildConfig.VERSION_NAME)))
                    .setFullVersion(full).setPlatform(if (desktop) "Linux" else "Android").setMobile(!desktop).build())
            }
        }
        // Which app a page is shown in is not for the sites to know.
        if (WebViewFeature.isFeatureSupported(WebViewFeature.REQUESTED_WITH_HEADER_ALLOW_LIST)) {
            WebSettingsCompat.setRequestedWithHeaderOriginAllowList(s, emptySet())
        }
        resize(tab, web)
        s.javaScriptCanOpenWindowsAutomatically = true
        if (WebViewFeature.isFeatureSupported(WebViewFeature.MUTE_AUDIO)) WebViewCompat.setAudioMuted(web, tab.muted)
    }

    /** Everything on a page gets larger, not only its letters: see inject.js. */
    private fun resize(tab: Tab, web: WebView) {
        val by = app.data.number("textSize")
        val whole = WebViewFeature.isFeatureSupported(WebViewFeature.WEB_MESSAGE_LISTENER) &&
            WebViewFeature.isFeatureSupported(WebViewFeature.DOCUMENT_START_SCRIPT)
        if (!whole) web.settings.textZoom = by else if (by <= 100 || tab.sized.isEmpty()) web.settings.textZoom = 100
        val size = "$by, ${tab.desktop}"
        if (!whole || tab.sized == size) return
        tab.sized = size
        tab.script?.remove()
        tab.script = WebViewCompat.addDocumentStartJavaScript(web, "$pageScript, $size);", setOf("*"))
        tab.main?.let { send(it, "scale", "$by") }
    }

    // ---- the browser's own pages

    private fun failurePage(url: String, problem: String): String {
        val host = Urls.host(url)
        val (title, text) = when {
            "INTERNET_DISCONNECTED" in problem || "NETWORK_CHANGED" in problem -> "인터넷에 연결되어 있지 않습니다" to "와이파이나 모바일 데이터를 확인하세요."
            "NAME_NOT_RESOLVED" in problem -> "사이트를 찾을 수 없습니다" to "$host 주소가 맞는지 확인하세요."
            "TIMED_OUT" in problem -> "사이트가 응답하지 않습니다" to "$host 에서 답이 오지 않습니다. 잠시 뒤 다시 해 보세요."
            "REFUSED" in problem || "RESET" in problem || "CLOSED" in problem -> "사이트에 연결할 수 없습니다" to "$host 이(가) 연결을 받지 않았습니다."
            else -> "페이지를 열 수 없습니다" to "잠시 뒤 다시 해 보세요."
        }
        val about = JSONObject().put("title", title).put("text", text).put("url", url).put("code", problem.removePrefix("net::"))
        return asset("failed.html").replace("{/*DATA*/}", about.toString().replace("<", "\\u003c"))
            .replace(Regex("<link rel=\"stylesheet\" href=\"(\\w+\\.css)\">")) { "<style>" + asset(it.groupValues[1]) + "</style>" }
    }

    private fun ownPage(tab: Tab, url: Uri): WebResourceResponse {
        val body = when (url.path) {
            "/newtab" -> {
                val favorites = app.data.favorites.filter { !it.folder }
                fun json(title: String, url: String, icon: String) = JSONObject().put("title", title).put("url", url).put("icon", icon)
                val o = JSONObject().put("private", tab.private).put("engine", app.data.text("searchEngine"))
                    .put("shortcuts", JSONArray(app.data.shortcuts.map { s -> json(s.title, s.url, favorites.find { it.url == s.url }?.icon.orEmpty()) }))
                    .put("favorites", JSONArray(favorites.filter { f -> app.data.shortcuts.none { it.url == f.url } }.take(12).map { json(it.title, it.url, it.icon) }))
                asset("start.html").replace("{/*DATA*/}", o.toString().replace("<", "\\u003c"))
            }
            "/failed" -> asset("failed.html")
            "/tokens.css" -> return answer("text/css", asset("tokens.css"))
            "/mobile.css" -> return answer("text/css", asset("mobile.css"))
            else -> return blocked()
        }
        return answer("text/html", body)
    }

    private fun answer(type: String, body: String) = WebResourceResponse(type, "utf-8", 200, "OK",
        mapOf("Cache-Control" to "no-store", "X-Frame-Options" to "DENY",
            "Content-Security-Policy" to "default-src 'none'; img-src data:; style-src 'self' 'unsafe-inline'; script-src 'unsafe-inline'; form-action 'none'"),
        ByteArrayInputStream(body.toByteArray()))

    private fun blocked() = WebResourceResponse("text/plain", "utf-8", 403, "Forbidden", emptyMap(),
        ByteArrayInputStream(ByteArray(0)))

    // ---- messages of page.js

    private fun onMessage(tab: Tab, kind: String, value: String, origin: String, isMain: Boolean, from: JavaScriptReplyProxy) {
        if (tab.web == null) return
        when (kind) {
            "hello" -> {
                // The first of a new page: what was there before is gone.
                if (isMain) {
                    tab.newPage()
                    tab.main = from
                    app.closeOffers(tab)
                    // The size was changed while this page was on its way.
                    if (value != tab.sized) send(from, "scale", "${app.data.number("textSize")}")
                }
                tab.frames += from
                if (tab.translated.isNotEmpty() && !isMain) send(from, "translate", tab.translated)
            }
            "media" -> {
                tab.audible[from] = value.toIntOrNull() ?: 0
                app.changed()
            }
            // What a page cannot grow by any more, only its letters do.
            "letters" -> if (isMain) tab.web?.settings?.textZoom = value.toIntOrNull()?.coerceIn(100, 200) ?: 100
            "lang" -> if (isMain) {
                tab.language = value.take(12)
                app.offerTranslation(tab)
            }
            "called" -> {
                val o = try { JSONObject(value) } catch (_: Exception) { return }
                tab.file = Tab.Made(from, o.optString("name"), o.optString("url"))
            }
            "texts" -> app.translator.answer(tab, value) { send(from, "translated", it) }
            "file" -> app.downloads.part(tab, value)
            "file-failed" -> app.notice("파일을 내려받지 못했습니다")
            else -> onLogin(tab, kind, value, origin, isMain, from)
        }
    }

    fun send(to: JavaScriptReplyProxy, kind: String, value: String, origin: String = "", password: String = "") {
        val o = JSONObject().put("kind", kind).put("value", value)
        if (origin.isNotEmpty()) o.put("origin", origin)
        if (password.isNotEmpty()) o.put("password", password)
        try {
            to.postMessage(o.toString())
        } catch (_: Exception) { // the frame is gone
        }
    }

    // As in host/views/browser_tab.cpp.
    private fun onLogin(tab: Tab, kind: String, value: String, origin: String, isMain: Boolean, from: JavaScriptReplyProxy) {
        if (tab.private || !app.passwordsUsable || !Urls.acceptsPasswords(origin)) return
        when (kind) {
            "page" -> {
                val trying = tab.trying ?: return
                if (!isMain) return
                // The next page after a login: the same form again means that it failed.
                if (value != "password") loginWorked(tab)
                else if (origin == trying.origin) tab.trying = null
            }
            "form" -> {
                tab.loginFrame = from
                tab.loginOrigin = origin
                app.offerLogin(tab)
            }
            // In the field: offered again, if it was put away, but not with every letter.
            "field" -> {
                val typed = try { JSONObject(value).optString("typed") } catch (_: Exception) { return }
                tab.loginFrame = from
                tab.loginOrigin = origin
                if (typed.isEmpty() && !app.justFilled()) app.offerLogin(tab)
            }
            "user" -> tab.lastUser = value.trim().take(500)
            "login" -> {
                val o = try { JSONObject(value) } catch (_: Exception) { return }
                val user = o.optString("user").trim().ifEmpty { tab.lastUser }.take(500)
                val password = o.optString("password")
                if (password.isEmpty() || password.length > 1000) return
                val made = Tab.MadeLogin(origin, user, password)
                tab.trying = made
                tab.web?.postDelayed({ if (tab.trying === made) tab.trying = null }, 5 * 60_000)
            }
            "login-gone" -> loginWorked(tab)
        }
    }

    private fun loginWorked(tab: Tab) {
        tab.made = tab.trying ?: return
        tab.trying = null
        app.offerSaving(tab)
    }

    fun fill(tab: Tab, user: String, password: String) {
        val frame = tab.loginFrame ?: return
        send(frame, "fill", user, tab.loginOrigin, password)
    }

    // ---- what a page does

    private inner class Client(val tab: Tab) : WebViewClient() {
        override fun shouldInterceptRequest(view: WebView, request: WebResourceRequest): WebResourceResponse? {
            if (request.url.host != OWN_HOST) return null
            // Its favorites are nobody else's business: only as a page of its own.
            val ours = request.isForMainFrame || request.url.path in listOf("/tokens.css", "/mobile.css")
            return if (ours) ownPage(tab, request.url) else blocked()
        }

        override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest): Boolean {
            val url = request.url.toString()
            // What our own start page asks for. Other pages may not.
            if (request.url.host == OWN_HOST && Urls.isOwn(view.url)) when (request.url.path) {
                "/type" -> {
                    view.post { if (tab === app.tabs.active) app.editAddress() }
                    return true
                }
                "/shortcuts" -> {
                    view.post { app.panel.show("shortcuts") }
                    return true
                }
            }
            val scheme = request.url.scheme?.lowercase() ?: return false
            if (scheme in INSIDE) {
                if (!request.isForMainFrame || !tab.desktop || Urls.forComputer(url) == null) return false
                val host = Urls.host(url)
                // Its page for computers led back here: there is none.
                if (Urls.host(tab.left) == host) { tab.phoneOnly += host; tab.left = "" }
                val other = app.addressFor(tab, url)
                if (other == url) return false
                view.post { view.loadUrl(other) }
                return true
            }
            if (request.isForMainFrame || request.hasGesture()) app.openOutside(tab, url, request.hasGesture())
            return true
        }

        override fun onPageStarted(view: WebView, url: String, favicon: Bitmap?) {
            if (tab.url != url) {
                tab.icon = ""
                tab.secure = false
            }
            tab.url = url
            tab.problem = ""
            tab.progress = 5
            app.changed()
        }

        override fun doUpdateVisitedHistory(view: WebView, url: String, isReload: Boolean) {
            tab.url = url
            tab.secure = isSafe(view, url)
            if (!tab.private && !tab.agent && !isReload && tab.problem.isEmpty()) app.data.visit(url, view.title.orEmpty())
            app.changed()
        }

        override fun onReceivedError(view: WebView, request: WebResourceRequest, error: WebResourceError) {
            if (request.isForMainFrame && Urls.isWeb(request.url.toString()) && !goBackFrom(view)) tab.problem = error.description.toString()
        }

        override fun onReceivedHttpError(view: WebView, request: WebResourceRequest, response: WebResourceResponse) {
            if (request.isForMainFrame) goBackFrom(view)
        }

        /** The address for computers, or for phones, that was made up does not exist. */
        private fun goBackFrom(view: WebView): Boolean {
            val to = tab.left.ifEmpty { return false }
            tab.left = ""
            tab.phoneOnly += Urls.host(to)
            view.post { if (tab.web === view) view.loadUrl(to) }
            return true
        }

        private fun isSafe(view: WebView, url: String) =
            url.startsWith("https://") && view.certificate != null && Urls.host(url) !in trusted

        override fun onPageFinished(view: WebView, url: String) {
            // Written into the page that stands there already, so that going back
            // does not lead to the one that failed.
            if (tab.problem.isNotEmpty()) view.evaluateJavascript(
                "document.open();document.write(${JSONObject.quote(failurePage(url, tab.problem))});document.close()", null)
            tab.progress = 100
            tab.left = ""
            view.settings.cacheMode = WebSettings.LOAD_DEFAULT
            tab.title = view.title.orEmpty()
            tab.secure = isSafe(view, url)
            app.pictureSoon(tab)
            app.changed()
        }

        override fun onReceivedSslError(view: WebView, handler: SslErrorHandler, error: SslError) {
            val host = Urls.host(error.url)
            if (host in trusted) return handler.proceed()
            if (Urls.host(view.url) != host && Urls.host(tab.url) != host) return handler.cancel()
            app.ask("이 연결은 안전하지 않습니다",
                "$host 의 보안 인증서를 믿을 수 없습니다. 다른 사람이 내용을 보거나 바꿀 수 있습니다.",
                "돌아가기", "위험을 알고 열기", { handler.cancel(); app.stayed(tab) }) {
                trusted += host
                handler.proceed()
            }
        }

        override fun onReceivedHttpAuthRequest(view: WebView, handler: HttpAuthHandler, host: String, realm: String) {
            app.askHttpLogin(host, realm, { handler.cancel() }) { user, password -> handler.proceed(user, password) }
        }

        override fun onRenderProcessGone(view: WebView, detail: RenderProcessGoneDetail): Boolean {
            app.pageDied(tab, view, detail.didCrash())
            return true
        }
    }

    private val trusted = mutableSetOf<String>() // until the app ends

    private inner class Chrome(val tab: Tab) : WebChromeClient() {
        override fun onProgressChanged(view: WebView, progress: Int) {
            tab.progress = progress
            app.showProgress(tab)
        }

        override fun onReceivedTitle(view: WebView, title: String?) {
            tab.title = title.orEmpty()
            if (!tab.private) view.url?.let { app.data.titled(it, tab.title) }
            app.changed()
        }

        override fun onReceivedIcon(view: WebView, icon: Bitmap) {
            tab.icon = Images.dataUrl(icon, 32)
            app.changed()
        }

        override fun onJsBeforeUnload(view: WebView, url: String, message: String?, result: JsResult): Boolean {
            // Its answer goes to the page, so there has to be one, whoever is in front.
            if (app.isFinishing) return false
            app.ask("이 페이지에서 나갈까요?", "입력한 내용이 저장되지 않을 수 있습니다.", "머무르기", "나가기",
                { result.cancel(); app.stayed(tab) }) { result.confirm() }
            return true
        }

        override fun onCreateWindow(view: WebView, isDialog: Boolean, isUserGesture: Boolean, message: Message): Boolean {
            val origin = Urls.origin(view.url)
            val allowed = app.data.permission(origin, "popups") ?: !app.data.flag("blockPopups")
            if (!isUserGesture && !allowed) {
                app.popupBlocked(tab, origin)
                return false
            }
            val opened = app.newTab(null, tab.private, opener = tab)
            // What a page of an agent opens does not take the screen from the user.
            if (!tab.agent || tab === app.tabs.active) app.select(opened)
            (message.obj as WebView.WebViewTransport).webView = opened.web
            message.sendToTarget()
            return true
        }

        override fun onCloseWindow(window: WebView) {
            // Only what a page opened can it close.
            if (tab.opener != 0) window.post { app.closeTab(tab) }
        }

        override fun onShowCustomView(view: View, callback: CustomViewCallback) = app.enterFullscreen(view, callback)
        override fun onHideCustomView() = app.leaveFullscreen()

        override fun onShowFileChooser(view: WebView, callback: ValueCallback<Array<Uri>>, params: FileChooserParams): Boolean {
            app.chooseFiles(callback, params)
            return true
        }

        override fun onPermissionRequest(request: PermissionRequest) {
            val wanted = request.resources.mapNotNull {
                when (it) {
                    PermissionRequest.RESOURCE_VIDEO_CAPTURE -> "camera"
                    PermissionRequest.RESOURCE_AUDIO_CAPTURE -> "microphone"
                    PermissionRequest.RESOURCE_PROTECTED_MEDIA_ID -> "protected"
                    else -> null
                }
            }
            // Playing bought films, which every browser does without asking.
            if (wanted == listOf("protected")) return request.grant(request.resources)
            if (wanted.isEmpty()) return request.deny()
            app.permit(tab, Urls.origin(request.origin.toString()), wanted) {
                if (it) request.grant(request.resources) else request.deny()
            }
        }

        override fun onGeolocationPermissionsShowPrompt(origin: String, callback: GeolocationPermissions.Callback) {
            app.permit(tab, Urls.origin(origin), listOf("location")) { callback.invoke(origin, it, false) }
        }
    }

    companion object {
        const val PRIVATE = "private"
        private const val OWN_HOST = "thuthi-browser.invalid"
        private val INSIDE = setOf("http", "https", "about", "data", "blob", "javascript")

        /** An intent: link as a page may start it: nothing but what is meant for browsers. */
        fun outside(url: String): Intent? = try {
            val intent = if (url.startsWith("intent:", true)) Intent.parseUri(url, Intent.URI_INTENT_SCHEME)
                else Intent(Intent.ACTION_VIEW, Uri.parse(url))
            val data = intent.data?.scheme?.lowercase()
            if (data == "file" || data == "content" || data == "javascript") null
            else intent.apply {
                addCategory(Intent.CATEGORY_BROWSABLE)
                component = null
                selector = null
                flags = Intent.FLAG_ACTIVITY_NEW_TASK
            }
        } catch (_: Exception) {
            null
        }
    }
}
