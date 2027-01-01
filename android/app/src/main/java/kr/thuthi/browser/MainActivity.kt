package kr.thuthi.browser

import android.app.Activity
import android.app.AlertDialog
import android.app.SearchManager
import android.app.role.RoleManager
import android.content.ClipData
import android.content.ClipDescription
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.content.pm.ShortcutInfo
import android.content.pm.ShortcutManager
import android.content.res.Configuration
import android.graphics.Bitmap
import android.graphics.Rect
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.RippleDrawable
import android.content.res.ColorStateList
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.Message
import android.os.PersistableBundle
import android.os.SystemClock
import android.print.PrintAttributes
import android.print.PrintManager
import android.provider.MediaStore
import android.text.Editable
import android.text.InputType
import android.text.TextUtils
import android.text.TextWatcher
import android.view.ContextThemeWrapper
import android.view.Gravity
import android.view.KeyEvent
import android.view.PixelCopy
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputMethodManager
import android.view.textclassifier.TextClassifier
import android.webkit.ValueCallback
import android.webkit.WebChromeClient
import android.webkit.WebStorage
import android.webkit.WebView
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.ImageButton
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.addCallback
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.core.content.FileProvider
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.webkit.ProfileStore
import androidx.webkit.WebStorageCompat
import androidx.webkit.WebViewCompat
import androidx.webkit.WebViewFeature
import java.io.File

/** The window: address bar, page, buttons, and the panels over them. */
class MainActivity : ComponentActivity() {
    lateinit var data: UserData
    lateinit var vault: Vault
    lateinit var tabs: Tabs
    lateinit var pages: Pages
    lateinit var panel: Panel
    lateinit var downloads: Downloads
    lateinit var link: Link
    lateinit var nearby: Nearby
    lateinit var updater: Updater
        private set
    lateinit var words: SearchWords
    lateinit var pull: Pull
        private set
    val translator = Translator()

    /** What WebViews are made with: its theme is the colour scheme pages see. */
    lateinit var pageContext: ContextThemeWrapper
    var dark = false
        private set
    private var colors = emptyMap<String, Int>()
    private val handler = Handler(Looper.getMainLooper())

    private lateinit var root: FrameLayout
    private lateinit var column: LinearLayout
    private lateinit var addressBar: SwipeBar
    private lateinit var addressBox: LinearLayout
    private lateinit var siteButton: ImageButton
    private lateinit var address: EditText
    private lateinit var reload: ImageButton
    private lateinit var progress: View
    private lateinit var noticeBar: LinearLayout
    private lateinit var noticeText: TextView
    private lateinit var noticeButtons: LinearLayout
    lateinit var content: FrameLayout
        private set
    private lateinit var findBar: LinearLayout
    private lateinit var findText: EditText
    private lateinit var findCount: TextView
    private lateinit var buttons: LinearLayout
    private lateinit var tabCount: TextView
    private val toolbar = HashMap<String, View>() // by the name of the button
    private lateinit var icons: Map<String, String>
    private var insets: WindowInsetsCompat? = null
    private var ready = false

    val passwordsUsable get() = data.flag("savePasswords") && !data.flag("remote")

    fun dp(n: Int) = (n * resources.displayMetrics.density).toInt()
    /** In the bars, which get larger and smaller as a whole when the user says so. */
    fun bar(n: Int) = (n * resources.displayMetrics.density * barSize).toInt()
    private var barSize = 1f
    fun color(name: String) = colors[name] ?: 0xff888888.toInt()

    // ---- starting

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        data = UserData(this)
        vault = Vault(this) { changed() }
        vault.lockAfter = data.number("lockVault")
        pageContext = object : ContextThemeWrapper(this, R.style.Light) {
            // "Web search" in the menu of selected text. It is for this browser, and what
            // is read in a private tab for no other app at all.
            override fun startActivity(intent: Intent) {
                val words = intent.getStringExtra(SearchManager.QUERY)
                if (intent.action != Intent.ACTION_WEB_SEARCH || words.isNullOrBlank()) return super.startActivity(intent)
                val tab = tabs.active ?: return
                select(newTab(Urls.search(words.trim().take(2000), data.text("searchEngine")), tab.private, tab))
            }
        }
        pages = Pages(this)
        tabs = Tabs(this)
        downloads = Downloads(this)
        words = SearchWords(this)
        pull = Pull(this)
        icons = Images.icons(pages.asset("panel.js"))
        link = Link(this)
        nearby = Nearby(this, link)
        data.saved = { link.dataSaved() }
        updater = Updater.of(this)
        updater.changed = { changed(); offerUpdate() }
        forgetPrivate()
        applyRemote()
        build()
        panel = Panel(this)
        root.addView(panel.view, FrameLayout.LayoutParams(-1, -1))
        applyTheme()
        tabs.load(data.flag("restoreTabs"))
        ready = true
        val opened = savedInstanceState == null && open(intent)
        if (!opened) select(tabs.active ?: newTab(Urls.NEW_TAB, false))
        onBackPressedDispatcher.addCallback(this) { goBack() }
    }

    fun replacePanel() {
        root.removeView(panel.view)
        panel.view.destroy()
        hideFromScreenshots(false)
        coverWindow(false)
        panel = Panel(this)
        root.addView(panel.view, FrameLayout.LayoutParams(-1, -1))
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        open(intent)
    }

    /** What another app, or the home screen, wants to see. */
    private fun open(intent: Intent): Boolean {
        val typed = when (intent.action) {
            Intent.ACTION_VIEW -> intent.dataString?.takeIf { Urls.isWeb(it) }
            Intent.ACTION_WEB_SEARCH -> intent.getStringExtra("query")
            Intent.ACTION_SEND -> intent.getStringExtra(Intent.EXTRA_TEXT)?.let { text ->
                Regex("https?://\\S+").find(text)?.value ?: text
            }
            else -> null
        }
        if (typed.isNullOrBlank()) return false
        panel.close()
        val url = Urls.resolve(typed.take(4000), data.text("searchEngine"))
        if (!Urls.isWeb(url)) return false
        select(newTab(url, false).also { it.fromApp = intent.action == Intent.ACTION_VIEW })
        return true
    }

    override fun onResume() {
        super.onResume()
        tabs.active?.let { if (it.web == null && ready) select(it) else it.web?.onResume() }
        if (ready) changed()
    }

    override fun onStart() {
        super.onStart()
        front = true
        updater.arrive(data.flag("autoUpdate"))
        offerUpdate()
        link.setFront(true)
        nearby.setFront(true)
    }

    override fun onStop() {
        front = false
        inUse = { tabs.all.any { it.private || it.isPlaying || it.agent } || downloads.busy }
        nearby.setFront(false)
        link.setFront(false)
        super.onStop()
    }

    override fun onPause() {
        super.onPause()
        android.webkit.CookieManager.getInstance().flush()
        if (tabs.active?.isPlaying == false) tabs.active?.web?.onPause()
        tabs.save()
        data.flush()
    }

    override fun onDestroy() {
        updater.changed = null
        inUse = { false }
        tabs.all.forEach { it.web?.destroy() }
        panel.view.destroy()
        vault.lock()
        super.onDestroy()
    }

    override fun onTrimMemory(level: Int) {
        super.onTrimMemory(level)
        if (level >= TRIM_MEMORY_BACKGROUND) tabs.sleep(1)
    }

    override fun onConfigurationChanged(config: Configuration) {
        super.onConfigurationChanged(config)
        applyTheme()
    }

    // ---- the window

    private fun button(icon: String, label: String, tap: (View) -> Unit) = ImageButton(this).apply {
        tag = icon
        contentDescription = label
        tooltipText = label
        setPadding(bar(11), bar(11), bar(11), bar(11))
        scaleType = android.widget.ImageView.ScaleType.FIT_CENTER
        setOnClickListener(tap)
        Motion.press(this)
    }

    private fun build() {
        root = FrameLayout(this)
        column = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        root.addView(column, FrameLayout.LayoutParams(-1, -1))
        content = FrameLayout(this)
        content.addView(pull.mark)
        buildBars()
        setContentView(root)
        ViewCompat.setOnApplyWindowInsetsListener(root) { _, given ->
            insets = given
            applyInsets()
            WindowInsetsCompat.CONSUMED
        }
    }

    private fun buildBars() {
        barSize = data.number("uiSize") / 100f
        siteButton = button(Icon.SEARCH, "사이트 정보") { if (tabs.active?.isNew == false) panel.show("site") else editAddress() }
        address = EditText(this).apply {
            background = null
            setSingleLine()
            textSize = 15 * barSize
            hint = "검색 또는 주소 입력"
            contentDescription = "주소 표시줄"
            setPadding(0, 0, 0, 0)
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_URI
            imeOptions = EditorInfo.IME_ACTION_GO
            setSelectAllOnFocus(true)
            ellipsize = TextUtils.TruncateAt.END
            importantForAutofill = View.IMPORTANT_FOR_AUTOFILL_NO
        }
        address.setOnFocusChangeListener { _, focused -> editing(focused) }
        address.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) = Unit
            override fun onTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) = Unit
            override fun afterTextChanged(s: Editable) {
                if (address.hasFocus()) panel.suggest(s.toString())
            }
        })
        address.setOnEditorActionListener { _, _, event ->
            if (event == null || event.action == KeyEvent.ACTION_DOWN) {
                val typed = address.text.toString()
                if (typed.isNotBlank()) tabs.active?.let { openTyped(it, typed) }
            }
            true
        }
        reload = button(Icon.RELOAD, "새로 고침") {
            val tab = tabs.active
            when {
                address.hasFocus() -> address.setText("")
                tab == null -> Unit
                tab.progress < 100 -> stop(tab)
                else -> reload(tab)
            }
        }
        addressBox = LinearLayout(this).apply {
            gravity = Gravity.CENTER_VERTICAL
            addView(siteButton, LinearLayout.LayoutParams(bar(44), bar(44)))
            addView(address, LinearLayout.LayoutParams(0, -1, 1f))
            addView(reload, LinearLayout.LayoutParams(bar(44), bar(44)))
        }
        addressBar = SwipeBar(this).apply {
            // While something is typed a finger moves the text.
            ready = { !address.hasFocus() && !panel.covers }
            pageIsBelow = { !data.flag("addressBottom") }
            sideways = ::dragTab
            released = ::dropTab
            towardsPage = ::showTabs
            setPadding(bar(8), bar(6), bar(8), bar(6))
            // Takes the focus from the address, so that nothing else gets it.
            isFocusableInTouchMode = true
            addView(addressBox, LinearLayout.LayoutParams(-1, bar(44)))
        }
        progress = View(this).apply { pivotX = 0f; alpha = 0f }

        noticeText = TextView(this).apply {
            textSize = 14 * barSize
            maxLines = 3
            ellipsize = TextUtils.TruncateAt.END
        }
        noticeButtons = LinearLayout(this)
        noticeBar = LinearLayout(this).apply {
            gravity = Gravity.CENTER_VERTICAL
            minimumHeight = bar(52)
            setPadding(bar(16), bar(4), bar(4), bar(4))
            visibility = View.GONE
            addView(noticeText, LinearLayout.LayoutParams(0, -2, 1f))
            addView(noticeButtons)
        }

        findText = EditText(this).apply {
            background = null
            setSingleLine()
            textSize = 15 * barSize
            hint = "페이지에서 찾기"
            imeOptions = EditorInfo.IME_ACTION_SEARCH
            setOnEditorActionListener { _, _, _ -> tabs.active?.web?.findNext(true); true }
        }
        findText.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) = Unit
            override fun onTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) = Unit
            override fun afterTextChanged(s: Editable) {
                if (s.isEmpty()) findCount.text = ""
                tabs.active?.web?.findAllAsync(s.toString())
            }
        })
        findCount = TextView(this).apply { textSize = 13 * barSize }
        findBar = LinearLayout(this).apply {
            gravity = Gravity.CENTER_VERTICAL
            setPadding(bar(16), 0, bar(4), 0)
            visibility = View.GONE
            addView(findText, LinearLayout.LayoutParams(0, bar(48), 1f))
            addView(findCount)
            addView(button(Icon.UP, "이전") { tabs.active?.web?.findNext(false) }, LinearLayout.LayoutParams(bar(44), bar(44)))
            addView(button(Icon.DOWN, "다음") { tabs.active?.web?.findNext(true) }, LinearLayout.LayoutParams(bar(44), bar(44)))
            addView(button(Icon.STOP, "찾기 닫기") { closeFind() }, LinearLayout.LayoutParams(bar(44), bar(44)))
        }

        tabCount = TextView(this).apply {
            gravity = Gravity.CENTER
            textSize = 12 * barSize
            typeface = android.graphics.Typeface.DEFAULT_BOLD
        }
        buttons = LinearLayout(this)
        fillToolbar()
        arrange()
    }

    // ---- the toolbar

    private fun fillToolbar() {
        (tabCount.parent as? ViewGroup)?.removeView(tabCount)
        buttons.removeAllViews()
        toolbar.clear()
        for (id in data.text("toolbar").split(',')) {
            val about = Toolbar.BUTTONS[id] ?: continue
            val view = if (id == "tabs") FrameLayout(this).apply {
                contentDescription = about.label
                tag = ""
                isClickable = true
                isFocusable = true
                addView(tabCount, FrameLayout.LayoutParams(bar(24), bar(24), Gravity.CENTER))
                setOnClickListener { press(id) }
                Motion.press(this)
            } else button(icons[about.icon].orEmpty(), about.label) { press(id) }
            if (id == "tabs") view.setOnLongClickListener { press("newTab"); true }
            if (id == "back" || id == "forward") view.setOnLongClickListener { panel.show("pages", id); true }
            if (id == "menu") {
                view.setOnLongClickListener { panel.show("toolbar"); true }
                view.foreground = updateDot
            }
            toolbar[id] = view
            buttons.addView(view, LinearLayout.LayoutParams(0, bar(48), 1f))
        }
    }

    private fun press(id: String) {
        val tab = tabs.active ?: return
        val web = Urls.isWeb(tab.url)
        hideKeyboard()
        when (id) {
            "back" -> if (tab.web?.canGoBack() == true) tab.web?.goBack() else if (leadsBack(tab)) leaveTab(tab)
            "forward" -> tab.web?.goForward()
            "newTab" -> select(newTab(Urls.NEW_TAB, tab.private))
            "tabs" -> showTabs()
            "menu" -> panel.show("menu")
            "home" -> navigate(tab, Urls.NEW_TAB)
            "reload" -> if (tab.progress < 100) stop(tab) else reload(tab)
            "star" -> if (web) toggleFavorite(tab)
            "favorites", "history", "downloads", "passwords", "pc" -> panel.show(id)
            "share" -> if (web) share(tab.url, tab.title)
            "find" -> openFind()
            "translate" -> if (web) panel.show("translate")
            "desktop" -> if (web) toggleDesktop(tab)
            "private" -> if (canBePrivate) select(newTab(Urls.NEW_TAB, true)) else notice("이 폰에서는 시크릿 탭을 쓸 수 없습니다")
            "top" -> toTop(tab)
        }
    }

    fun toggleFavorite(tab: Tab) {
        val had = data.favoriteOf(tab.url)
        if (had != null) data.removeFavorite(had.id) else data.addFavorite(tab.url, tab.title, tab.icon)
        startChanged()
        toolbar["star"]?.let(::pop)
        changed()
    }

    fun toggleDesktop(tab: Tab) {
        tab.desktop = !tab.desktop
        tab.phoneOnly.clear()
        tab.left = ""
        tab.web?.let { web ->
            pages.applySettings(tab, web)
            // A site leads phones to another address, and seldom back from there.
            val to = if (tab.desktop) addressFor(tab, web.originalUrl?.takeIf { Urls.isWeb(it) && Urls.host(it) != Urls.host(tab.url) } ?: tab.url)
                else addressForPhone(tab)
            // The way there may be remembered from before.
            web.settings.cacheMode = android.webkit.WebSettings.LOAD_NO_CACHE
            // Not reloaded: that would keep how far it was zoomed in, and show a corner.
            web.loadUrl(to)
        }
        tabs.save()
        changed()
    }

    /** Where to go for |url|: for computers not to m.example.com, unless there is nothing else. */
    fun addressFor(tab: Tab, url: String): String {
        if (!tab.desktop || Urls.host(url) in tab.phoneOnly) return url
        val other = Urls.forComputer(url) ?: return url
        tab.left = url
        tab.phoneHost = Urls.host(url)
        return other
    }

    private fun addressForPhone(tab: Tab): String {
        val phone = tab.phoneHost.ifEmpty { return tab.url }
        tab.phoneHost = ""
        val computer = Urls.host(Urls.forComputer("https://$phone/"))
        if (Urls.host(tab.url).removePrefix("www.") != computer.removePrefix("www.")) return tab.url
        tab.left = tab.url
        return tab.url.replaceFirst(Regex("//[^/?#]+"), "//$phone")
    }

    private fun toTop(tab: Tab) {
        val web = tab.web ?: return
        android.animation.ObjectAnimator.ofInt(web, "scrollY", web.scrollY, 0).setDuration(300).apply { interpolator = Motion.ease }.start()
    }

    /** Something in the bar is new: it is there, and settles. */
    private fun pop(view: View) {
        view.animate().cancel()
        view.scaleX = 1.3f
        view.scaleY = 1.3f
        Motion.of(view).scaleX(1f).scaleY(1f).setDuration(240)
    }

    private var barsAway = false
    private var scrolled = 0
    private var movedAt = 0L

    /**
     * While reading down the bars give their room to the page, each unless the
     * user wants it fixed. A bar without room lies beyond the edge of the screen,
     * or behind the toolbar. The page is only resized once, before or after the
     * movement, and not on the way.
     */
    private fun moveBars(away: Boolean, animated: Boolean = true) {
        if (barsAway == away) return
        barsAway = away
        movedAt = android.os.SystemClock.uptimeMillis()
        scrolled = 0
        val below = data.flag("addressBottom")
        if (away) {
            addressGone = if (data.flag("fixAddress")) 0 else bar(56)
            toolbarGone = if (data.flag("fixToolbar")) 0 else bar(48)
        }
        val page = column.indexOfChild(content)
        // How far each is from where it is while the bars are there.
        val shifts = (0 until column.childCount).map { column.getChildAt(it) }.mapIndexed { i, view ->
            view to when {
                !below -> if (i <= page) -addressGone else toolbarGone
                i <= page -> 0
                view === findBar || view === buttons -> toolbarGone
                else -> addressGone + toolbarGone
            }
        }
        fun room(gone: Boolean) {
            val address = addressBar.layoutParams as LinearLayout.LayoutParams
            val tools = buttons.layoutParams as LinearLayout.LayoutParams
            address.topMargin = if (gone && !below) -addressGone else 0
            address.bottomMargin = if (gone && below) -addressGone else 0
            tools.bottomMargin = if (gone) -toolbarGone else 0
            column.requestLayout()
            roomGone = gone
            for ((view, shift) in shifts) view.translationY = if (gone) -shift.toFloat() else 0f
        }
        for ((view, _) in shifts) view.animate().cancel()
        if (away && !roomGone) room(true)
        else if (!away && !animated) room(false)
        if (animated) for ((view, shift) in shifts) {
            val move = Motion.of(view).translationY(if (away) 0f else -shift.toFloat()).setDuration(200)
            if (!away && view === buttons) move.withEndAction { if (!barsAway) room(false) }
        }
        fun reach(view: View, gone: Boolean) {
            view.importantForAccessibility = if (gone) View.IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS else View.IMPORTANT_FOR_ACCESSIBILITY_AUTO
        }
        reach(addressBar, away && addressGone > 0)
        reach(buttons, away && toolbarGone > 0)
    }

    private var roomGone = false
    private var addressGone = 0
    private var toolbarGone = 0

    fun showBars(animated: Boolean = true) = moveBars(false, animated)

    private fun pageScrolled(tab: Tab, web: WebView, by: Int) {
        if (data.flag("fixToolbar") && data.flag("fixAddress") || tab !== tabs.active || buttons.visibility != View.VISIBLE) return
        // Resizing the page moves it too, which is not the user's doing.
        if (android.os.SystemClock.uptimeMillis() - movedAt < 350) return
        scrolled = if (by > 0 == scrolled > 0) scrolled + by else by
        val long = web.contentHeight * web.scale - web.height > dp(160)
        when {
            web.scrollY <= dp(4) -> moveBars(false)
            scrolled > dp(32) && long && findBar.visibility != View.VISIBLE -> moveBars(true)
            scrolled < -dp(24) -> moveBars(false)
        }
    }

    private fun arrange() {
        moveBars(false, false)
        column.removeAllViews()
        val bars = listOf(addressBar to bar(56), progress to dp(2), noticeBar to -2)
        val page = { column.addView(content, LinearLayout.LayoutParams(-1, 0, 1f)) }
        if (data.flag("addressBottom")) {
            page()
            bars.reversed().forEach { (view, height) -> column.addView(view, LinearLayout.LayoutParams(-1, height)) }
        } else {
            bars.forEach { (view, height) -> column.addView(view, LinearLayout.LayoutParams(-1, height)) }
            page()
        }
        column.addView(findBar, LinearLayout.LayoutParams(-1, -2))
        column.addView(buttons, LinearLayout.LayoutParams(-1, bar(48)))
    }

    private fun applyInsets() {
        val given = insets ?: return
        val bars = given.getInsets(WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.displayCutout())
        val keyboard = given.getInsets(WindowInsetsCompat.Type.ime()).bottom
        root.setPadding(bars.left, bars.top, bars.right, maxOf(bars.bottom, keyboard))
        // While typing the page needs the room more.
        if (keyboard > 0) moveBars(false, false)
        buttons.visibility = if (keyboard > 0) View.GONE else View.VISIBLE
        panel.placeSuggestions()
    }

    /** Where the page is, in the window's column. Suggestions go there. */
    fun contentArea() = Rect(0, content.top, 0, column.height - content.bottom)

    fun applyTheme() {
        val system = resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK == Configuration.UI_MODE_NIGHT_YES
        dark = when (data.text("theme")) {
            "dark" -> true
            "light" -> false
            else -> system
        }
        pageContext.theme.applyStyle(if (dark) R.style.Dark else R.style.Light, true)
        val config = resources.configuration
        tabs.all.forEach { it.web?.dispatchConfigurationChanged(config) }
        panel.view.dispatchConfigurationChanged(config)
        paint()
    }

    private fun paint() {
        // Private tabs are dark whatever the theme.
        val dark = dark || tabs.active?.private == true
        colors = Images.tokens(pages.asset("tokens.css"), dark)
        root.setBackgroundColor(color("surface"))
        content.setBackgroundColor(color("surface"))
        for (bar in listOf(addressBar, buttons, findBar, noticeBar)) bar.setBackgroundColor(color("surface"))
        addressBox.background = GradientDrawable().apply {
            setColor(color("raised"))
            setStroke(dp(1), color("line"))
            cornerRadius = bar(22).toFloat()
        }
        for (field in listOf(address, findText)) {
            field.setTextColor(color("text"))
            field.setHintTextColor(color("muted"))
        }
        findCount.setTextColor(color("muted"))
        noticeText.setTextColor(color("text"))
        progress.setBackgroundColor(color("accent"))
        tabCount.setTextColor(color("text"))
        tabCount.background = GradientDrawable().apply {
            setStroke(bar(2) * 3 / 4, color("text"))
            cornerRadius = bar(6).toFloat()
        }
        paintIcons(column)
        WindowCompat.getInsetsController(window, root).apply {
            isAppearanceLightStatusBars = !dark
            isAppearanceLightNavigationBars = !dark
        }
        refresh()
    }

    private fun paintIcons(view: View) {
        val icon = view.tag as? String
        if (view is ImageButton && icon != null) view.setImageDrawable(Icon(this, icon, color("text")))
        if (icon != null) view.background = RippleDrawable(ColorStateList.valueOf(color("text") and 0x22ffffff), null, null)
        if (view is ViewGroup && view !== content) for (i in 0 until view.childCount) paintIcons(view.getChildAt(i))
    }

    private val refreshSoon = Runnable {
        refresh()
        panel.push()
    }

    /** Something the bars or a panel show may be different. */
    fun changed() {
        if (!ready) return
        handler.removeCallbacks(refreshSoon)
        handler.postDelayed(refreshSoon, 30)
    }

    private var paintedPrivate = false

    private fun refresh() {
        val tab = tabs.active ?: return
        if (paintedPrivate != tab.private) {
            paintedPrivate = tab.private
            return paint()
        }
        if (!address.hasFocus()) {
            val text = Urls.display(tab.url)
            if (address.text.toString() != text) address.setText(text)
        }
        val site = when {
            tab.isNew -> if (tab.private) Icon.MASK else Icon.SEARCH
            tab.secure -> Icon.LOCK
            else -> Icon.INFO
        }
        icon(siteButton, site)
        icon(reload, if (address.hasFocus() || tab.progress < 100) Icon.STOP else Icon.RELOAD)
        reload.contentDescription = if (address.hasFocus()) "지우기" else if (tab.progress < 100) "멈추기" else "새로 고침"
        val isWeb = Urls.isWeb(tab.url)
        for ((id, view) in toolbar) {
            val on = when (id) {
                "back" -> tab.web?.canGoBack() == true || leadsBack(tab)
                "forward" -> tab.web?.canGoForward() == true
                "star", "share", "find", "translate", "desktop" -> isWeb
                else -> true
            }
            view.isEnabled = on
            view.alpha = if (on) 1f else .35f
        }
        (toolbar["reload"] as? ImageButton)?.let { icon(it, if (tab.progress < 100) Icon.STOP else icons["reload"].orEmpty()) }
        (toolbar["star"] as? ImageButton)?.let { lit(it, data.favoriteOf(tab.url) != null) }
        (toolbar["desktop"] as? ImageButton)?.let { lit(it, tab.desktop) }
        val count = tabs.all.count { it.private == tab.private }.let { if (it > 99) "99" else "$it" }
        if (tabCount.text != count) {
            if (tabCount.text.isNotEmpty()) pop(tabCount)
            tabCount.text = count
        }
        updateDot.alpha = if (updater.state == "ready") 255 else 0
        toolbar["menu"]?.contentDescription = if (updater.state == "ready") "메뉴, 새 버전 있음" else "메뉴"
        drawProgress(tab)
    }

    /** On the menu button: the new version is in there. */
    private val updateDot = object : android.graphics.drawable.Drawable() {
        private val paint = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG)
        private var shown = 0
        override fun draw(canvas: android.graphics.Canvas) {
            if (shown == 0) return
            paint.color = color("accent")
            canvas.drawCircle(bounds.exactCenterX() + bar(9), bounds.exactCenterY() - bar(9), bar(4).toFloat(), paint)
        }
        override fun setAlpha(alpha: Int) { if (shown != alpha) { shown = alpha; invalidateSelf() } }
        override fun setColorFilter(filter: android.graphics.ColorFilter?) {}
        @Deprecated("Deprecated in Java") override fun getOpacity() = android.graphics.PixelFormat.TRANSLUCENT
    }

    /** Once for each version, and not over something else that is offered. */
    private fun offerUpdate() {
        if (!front || !ready || noticeShown) return
        if (updater.isNew()) return notice("${BuildConfig.VERSION_NAME} 버전으로 업데이트했습니다")
        if (updater.tell()) notice("새 버전(${updater.next?.version})이 준비되었습니다", "업데이트") { panel.show("update") }
    }

    private fun icon(view: ImageButton, name: String) {
        if (view.tag == name) return
        view.tag = name
        view.setImageDrawable(Icon(this, name, color("text")))
    }

    /** What is switched on has the colour for that. */
    private fun lit(view: ImageButton, on: Boolean) = (view.drawable as? Icon)?.tint(color(if (on) "accent" else "text"))

    private var progressOf: Tab? = null

    private fun drawProgress(tab: Tab) {
        val now = tab.progress / 100f
        val loading = tab.progress in 1..99
        if (progressOf !== tab || loading && now < progress.scaleX) {
            progress.animate().cancel()
            progress.scaleX = if (loading) now else 1f
            progress.alpha = if (loading) 1f else 0f
            progressOf = tab
        } else if (loading || progress.alpha > 0f) {
            if (loading) progress.alpha = 1f
            val move = Motion.of(progress).scaleX(if (loading) now else 1f).setDuration(200)
            if (!loading) move.withEndAction { Motion.of(progress).alpha(0f) }
        }
    }

    fun showProgress(tab: Tab) {
        if (tab !== tabs.active) return
        if (tab.progress < 30) showBars()
        drawProgress(tab)
        // The button is for stopping or reloading. refresh() must not come here: it would never rest.
        if (tab.progress == 100 || reload.tag == Icon.RELOAD) changed()
    }

    // ---- the address

    private fun editing(on: Boolean) {
        if (on) {
            val tab = tabs.active
            address.imeOptions = EditorInfo.IME_ACTION_GO or
                if (tab?.private == true) EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING else 0
            address.setText(tab?.url?.let { Urls.failed(it) ?: it }?.takeIf { !Urls.isOwn(it) }.orEmpty())
            address.post { address.selectAll() }
            panel.suggest("")
        } else {
            panel.endSuggestions()
            address.setSelection(0)
        }
        refresh()
    }

    /** From the start page, whose field only looks like one: suggestions are for the bar. */
    fun editAddress() {
        address.requestFocus()
        // The page still has the keyboard at this moment.
        handler.postDelayed({ if (address.hasFocus()) getSystemService(InputMethodManager::class.java).showSoftInput(address, 0) }, 100)
    }

    /** Puts a suggestion into the address bar, to go on from there. */
    fun editAddress(text: String): Boolean {
        address.setText(text)
        address.setSelection(text.length)
        return true
    }

    fun hideKeyboard() {
        val had = currentFocus
        if (address.hasFocus()) addressBar.requestFocus()
        getSystemService(InputMethodManager::class.java).hideSoftInputFromWindow((had ?: root).windowToken, 0)
    }

    fun openTyped(tab: Tab, typed: String) {
        val url = Urls.resolve(typed, data.text("searchEngine"))
        hideKeyboard()
        panel.close()
        val scheme = url.substringBefore(':').lowercase()
        when {
            Urls.isWeb(url) || url == "about:blank" -> navigate(tab, url)
            // Pasted scripts are how people are tricked into giving a site away.
            scheme in listOf("javascript", "data", "blob", "file", "content", "view-source") -> notice("열 수 없는 주소입니다")
            else -> openOutside(tab, url, true)
        }
    }

    fun navigate(tab: Tab, url: String) {
        tab.left = ""
        tab.url = addressFor(tab, url)
        wake(tab).loadUrl(tab.url)
        tab.web?.requestFocus()
        changed()
    }

    fun canPull(page: WebView) = tabs.active?.let { it.web === page && !it.isNew } == true && !panel.covers

    fun reload(page: WebView) { tabs.active?.takeIf { it.web === page }?.let(::reload) }

    private fun reload(tab: Tab) {
        // The page about a failure stands for the one that failed.
        val failed = Urls.failed(tab.url)
        if (failed != null) navigate(tab, failed) else tab.web?.reload()
    }

    /** A link for another app. Without a tap the user is asked first. */
    fun openOutside(tab: Tab, url: String, tapped: Boolean) {
        val intent = Pages.outside(url) ?: return
        val start = start@{
            try {
                startActivity(intent)
            } catch (_: Exception) {
                val fallback = intent.getStringExtra("browser_fallback_url")
                val store = intent.`package`?.let { "market://details?id=$it" }
                if (Urls.isWeb(fallback)) return@start navigate(tab, fallback!!)
                try {
                    startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(store ?: return@start notice("이 링크를 열 수 있는 앱이 없습니다"))))
                } catch (_: Exception) {
                    notice("이 링크를 열 수 있는 앱이 없습니다")
                }
            }
        }
        if (tapped) { start(); stayed(tab, true) }
        else if (tab === tabs.active) ask("다른 앱을 열까요?", "${Urls.host(tab.url)} 에서 다른 앱을 열려고 합니다.", "취소", "열기", {
            // Such links say where to go on without the app.
            val fallback = intent.getStringExtra("browser_fallback_url")
            if (Urls.isWeb(fallback)) navigate(tab, fallback!!) else stayed(tab, true)
        }, { start(); stayed(tab, true) })
    }

    /** What was asked for did not become a page, so the address is again that of the one that is there. */
    fun stayed(tab: Tab, done: Boolean = false) {
        val web = tab.web ?: return
        handler.post {
            val at = web.copyBackForwardList().currentItem?.url
            // A tab that was opened only for this has nothing to show.
            if (done && tab.web === web && tab.opener != 0 && (at == null || at == "about:blank")) {
                web.evaluateJavascript("document.body ? document.body.childNodes.length : 0") { inside ->
                    if (tab.web !== web || inside != "0") return@evaluateJavascript
                    tab.url = "about:blank"
                    close(tab)
                }
                return@post
            }
            if (tab.web !== web || at == null || tab.url == at) return@post
            tab.url = at
            tab.progress = 100
            showProgress(tab)
            changed()
        }
    }

    // ---- tabs

    /** A tab for a computer that drives the browser, behind the user's. */
    fun agentTab(url: String, group: Int): Tab {
        val tab = tabs.add(false, null)
        tab.agent = true
        tab.group = group
        tab.url = url
        wake(tab).loadUrl(url)
        changed()
        return tab
    }

    /** With no |url| the page that opened it fills it. */
    fun newTab(url: String?, private: Boolean, opener: Tab? = null): Tab {
        val tab = tabs.add(private, opener)
        if (opener != null) tab.group = opener.group
        if (url != null) {
            tab.url = addressFor(tab, url)
            wake(tab).loadUrl(tab.url)
        } else {
            tab.popup = true
            tab.url = "about:blank"
            wake(tab)
        }
        changed()
        return tab
    }

    private fun wake(tab: Tab): WebView = tab.web ?: pages.create(tab).also {
        tab.web = it
        tab.used = System.currentTimeMillis()
        // In the window from the start, else the page has no size.
        it.visibility = if (tab.agent) View.VISIBLE else View.INVISIBLE
        it.setOnScrollChangeListener { view, _, y, _, before -> pageScrolled(tab, view as WebView, y - before); pictureSoon(tab) }
        content.addView(it, 0, FrameLayout.LayoutParams(-1, -1))
        tabs.sleep(Tabs.AWAKE)
    }

    /** The page of a tab comes from the side where its tab is; a new one from below. */
    private fun bringIn(tab: Tab, web: WebView, before: Tab) {
        val order = tabs.shown(tab.private)
        val from = order.indexOf(before)
        val to = order.indexOf(tab)
        val isNew = web.url == null || tab.opener == before.id && to == from + 1 && tab.used == 0L
        web.animate().cancel()
        web.alpha = 0f
        if (isNew) web.translationY = dp(40).toFloat() else web.translationX = dp(if (to > from) 40 else -40).toFloat()
        Motion.of(web).alpha(1f).translationX(0f).translationY(0f).setDuration(200).withEndAction { putAway(before) }
    }

    private fun putAway(tab: Tab) {
        if (tab === tabs.active) return
        tab.web?.takeIf { !tab.agent && it.visibility == View.VISIBLE }?.let {
            it.animate().cancel()
            it.translationX = 0f
            it.visibility = View.INVISIBLE
            if (!tab.isPlaying) it.onPause()
        }
    }

    // The page goes along with a finger on the address bar, and the one beside it comes.
    private var beside: Tab? = null
    private fun sideOf(by: Float) = if (by < 0) content.width.toFloat() else -content.width.toFloat()

    private fun dragTab(by: Float) {
        val tab = tabs.active ?: return
        val next = tabs.beside(tab, if (by < 0) 1 else -1)
        if (next !== beside) {
            beside?.let(::putAway)
            beside = next
            next?.web?.apply {
                animate().cancel()
                alpha = 1f
                visibility = View.VISIBLE
                onResume()
            }
        }
        tab.web?.animate()?.cancel()
        tab.web?.translationX = if (next == null) by / 4 else by
        next?.web?.translationX = by + sideOf(by)
    }

    private fun dropTab(by: Float, speed: Float) {
        val tab = tabs.active ?: return
        val next = beside?.takeIf { it in tabs.all }
        beside = null
        val far = Math.abs(by) > content.width / 3 || Math.abs(speed) > dp(400) && speed < 0 == by < 0
        if (next != null && by != 0f && far) return select(next, by)
        tab.web?.let { Motion.of(it).translationX(0f) }
        next?.web?.let { Motion.of(it).translationX(sideOf(by)).withEndAction { putAway(next) } }
    }

    /** |dragged|: how far a finger has already moved the one before it. */
    fun select(tab: Tab, dragged: Float = 0f) {
        val before = tabs.active
        // Behind a panel nobody sees it move.
        val animated = before != null && before !== tab && before.web != null && ready && !panel.covers
        if (before !== tab) {
            leaveFullscreen()
            closeFind()
            // What was only said stays for its few seconds.
            if (noticeAbout != null) closeNotice()
            showBars()
            // One that is still on its way must not stay in between.
            for (other in tabs.all) if (other !== tab) putAway(other)
        }
        tabs.active = tab
        tab.used = System.currentTimeMillis()
        val asleep = tab.web == null
        val web = wake(tab)
        if (asleep) {
            val state = tab.state
            tab.state = null
            if (state == null || web.restoreState(state) == null) web.loadUrl(tab.url)
        }
        web.animate().cancel()
        web.alpha = 1f
        web.translationX = 0f
        web.translationY = 0f
        web.visibility = View.VISIBLE
        web.bringToFront()
        web.onResume()
        if (animated && dragged != 0f) {
            web.translationX = dragged + sideOf(dragged)
            Motion.of(web).translationX(0f).setDuration(200)
            Motion.of(before!!.web!!).translationX(-sideOf(dragged)).setDuration(200).withEndAction { putAway(before) }
        } else if (animated) bringIn(tab, web, before!!)
        else if (before != null && before !== tab) putAway(before)
        hideKeyboard()
        if (tab.isNew) addressBar.requestFocus() else web.requestFocus()
        if (Build.VERSION.SDK_INT >= 33) setRecentsScreenshotEnabled(!tab.private)
        tabs.save()
        pictureSoon(tab)
        offerTranslation(tab)
        changed()
    }

    fun closeTab(tab: Tab) = closeTabs(listOf(tab))

    /** Closes |those| as one step. Returns how many of them undoClose() can bring back. */
    fun closeTabs(those: List<Tab>): Int {
        ++tabs.step
        standIn = null
        // The one in front last, so that not all of them take its place in turn.
        those.sortedBy { it === tabs.active }.forEach(::close)
        return tabs.closed.count { it.step == tabs.step }
    }

    /** The empty tab that came because the last one was closed. */
    private var standIn: Tab? = null

    fun undoClose() {
        val those = tabs.closed.takeLastWhile { it.step == tabs.step }
        if (those.isEmpty()) return
        repeat(those.size) { tabs.closed.removeAt(tabs.closed.lastIndex) }
        tabs.bringBack(those)
        those.find { it.wasActive }?.let { select(it.tab) }
        standIn?.takeIf { it in tabs.all && it.isNew && it !== tabs.active }?.let { tabs.remove(it); discard(it) }
        standIn = null
        changed()
    }

    private fun close(tab: Tab) {
        if (tab !in tabs.all) return
        val next = tabs.afterClosing(tab)
        val wasActive = tab === tabs.active
        tabs.remove(tab)
        discard(tab)
        if (tab.private && tabs.all.none { it.private }) forgetPrivate()
        if (wasActive) select(next ?: newTab(Urls.NEW_TAB, false).also { standIn = it })
        changed()
    }

    /** What the start page shows is different. */
    fun startChanged() = tabs.all.filter { it.isNew }.forEach { it.web?.reload() }

    fun discard(tab: Tab) {
        val web = tab.web ?: return
        tab.web = null
        tab.popup = false
        tab.newPage()
        content.removeView(web)
        web.destroy()
    }

    fun reopen() {
        val last = tabs.closed.removeLastOrNull() ?: return notice("다시 열 탭이 없습니다")
        tabs.bringBack(listOf(last))
        select(last.tab)
    }

    /** Everything the private tabs left. */
    private fun forgetPrivate() {
        if (!WebViewFeature.isFeatureSupported(WebViewFeature.MULTI_PROFILE)) return
        val store = ProfileStore.getInstance()
        if (Pages.PRIVATE !in store.allProfileNames) return
        downloads.forgetPictures()
        val profile = store.getOrCreateProfile(Pages.PRIVATE)
        profile.cookieManager.removeAllCookies(null)
        profile.cookieManager.flush()
        profile.webStorage.deleteAllData()
        profile.geolocationPermissions.clearAll()
        if (WebViewFeature.isFeatureSupported(WebViewFeature.DELETE_BROWSING_DATA)) {
            WebStorageCompat.deleteBrowsingData(profile.webStorage) {}
        }
    }

    val canBePrivate get() = WebViewFeature.isFeatureSupported(WebViewFeature.MULTI_PROFILE) && !data.flag("remote")

    fun pageDied(tab: Tab, web: WebView, crashed: Boolean) {
        if (tab.web !== web) return
        val url = tab.url
        val now = SystemClock.elapsedRealtime()
        if (tab === tabs.active) leaveFullscreen()
        // The phone took the memory for something else. It comes back when it is looked at.
        if (!crashed && (tab.diedAt == 0L || now - tab.diedAt > 20_000)) {
            tab.diedAt = now
            tab.state = Bundle().also { web.saveState(it) }.takeIf { !it.isEmpty }
            discard(tab)
            if (tab === tabs.active && front) select(tab)
            return
        }
        discard(tab)
        tab.state = null
        tab.url = if (Urls.isOwn(url)) url else Urls.OWN + "failed?url=" + Uri.encode(url)
        if (tab === tabs.active) select(tab)
    }

    private fun showTabs() {
        hideKeyboard()
        capture { panel.show("tabs") }
    }

    private val picture = Runnable {
        val tab = tabs.active
        // Only while nothing but the page is there to be seen.
        if (front && tab != null && tab.progress == 100 && !panel.covers && fullscreen == null && !address.hasFocus()) capture {}
    }

    /** Once it has come to rest. By the time a tab is left it is too late for a picture. */
    fun pictureSoon(tab: Tab) {
        if (tab !== tabs.active) return
        handler.removeCallbacks(picture)
        handler.postDelayed(picture, 900)
    }

    /** What the tab looks like, for the list of tabs. */
    private fun capture(then: () -> Unit) {
        val tab = tabs.active
        if (tab?.web == null || content.width == 0 || content.height == 0) return then()
        val at = IntArray(2).also { content.getLocationInWindow(it) }
        val width = 360
        val bitmap = Bitmap.createBitmap(width, (width.toLong() * content.height / content.width).toInt().coerceIn(1, 900), Bitmap.Config.ARGB_8888)
        try {
            PixelCopy.request(window, Rect(at[0], at[1], at[0] + content.width, at[1] + content.height), bitmap, {
                if (it == PixelCopy.SUCCESS) tabs.setPicture(tab, Images.jpeg(bitmap))
                then()
            }, handler)
        } catch (_: IllegalArgumentException) {
            then()
        }
    }

    private fun goBack() {
        val tab = tabs.active
        when {
            fullscreen != null -> fullscreenDone?.onCustomViewHidden() ?: leaveFullscreen()
            address.hasFocus() -> hideKeyboard()
            panel.isOpen -> panel.back()
            findBar.visibility == View.VISIBLE -> closeFind()
            tab == null -> finish()
            tab.web?.canGoBack() == true -> tab.web?.goBack()
            leadsBack(tab) -> leaveTab(tab)
            else -> moveTaskToBack(true)
        }
    }

    /** Before its first page is whoever opened the tab. */
    private fun leadsBack(tab: Tab) = tab.fromApp || tab.opener != 0 && tabs.all.any { it.id == tab.opener }

    private fun leaveTab(tab: Tab) {
        if (tab.fromApp) moveTaskToBack(true)
        closeTab(tab)
    }

    private fun stop(tab: Tab) {
        tab.web?.stopLoading()
        stayed(tab)
    }

    // ---- messages below the address

    private var noticeAbout: Any? = null
    private var noticeShown = false
    private val hideNotice = Runnable { closeNotice() }

    fun closeNotice() {
        handler.removeCallbacks(hideNotice)
        noticeAbout = null
        noticeShown = false
        Motion.vanish(noticeBar, -dp(12).toFloat())
        handler.post { tabs.active?.let(::offerTranslation) } // it may have waited
    }

    /** What was offered about a page goes with it, but not what comes after it. */
    fun closeOffers(tab: Tab) {
        if (noticeAbout == "login" to tab.id || noticeAbout == "language" to tab.id) closeNotice()
    }

    fun notice(text: String, action: String? = null, run: () -> Unit = {}) {
        if (panel.isOpen) panel.say(text)
        if (!panel.isOpen || action != null) offer(null, text, if (action == null) emptyList() else listOf(action to run))
    }

    private fun offer(about: Any?, text: String, actions: List<Pair<String, () -> Unit>>, declined: () -> Unit = {}) {
        handler.removeCallbacks(hideNotice)
        noticeAbout = about
        noticeText.text = text
        noticeButtons.removeAllViews()
        for ((label, run) in actions) {
            noticeButtons.addView(TextView(this).apply {
                this.text = label
                textSize = 14 * barSize
                typeface = android.graphics.Typeface.DEFAULT_BOLD
                gravity = Gravity.CENTER
                isClickable = true
                isFocusable = true
                maxWidth = bar(180)
                setSingleLine()
                ellipsize = TextUtils.TruncateAt.END
                setTextColor(color("accent"))
                setPadding(bar(12), 0, bar(12), 0)
                background = RippleDrawable(ColorStateList.valueOf(color("text") and 0x22ffffff), null, null)
                setOnClickListener { closeNotice(); run() }
            }, LinearLayout.LayoutParams(-2, bar(44)))
        }
        noticeButtons.addView(button(Icon.STOP, "닫기") { closeNotice(); declined() }.apply {
            setImageDrawable(Icon(this@MainActivity, Icon.STOP, color("muted")))
            background = null
        }, LinearLayout.LayoutParams(bar(44), bar(44)))
        noticeShown = true
        if (data.flag("addressBottom")) showBars(false)
        Motion.appear(noticeBar, -dp(12).toFloat())
        if (about == null) handler.postDelayed(hideNotice, 6000)
    }

    fun offerTranslation(tab: Tab) {
        val to = data.text("translateTo")
        if (tab !== tabs.active || !Urls.isWeb(tab.url) || !data.flag("offerTranslation") || tab.translated.isNotEmpty() || tab.problem.isNotEmpty() || tab.language.isEmpty() || tab.offered || noticeShown) return
        if (tab.language == to || tab.language.startsWith(to) || !translator.knows(tab.language)) return
        tab.offered = true
        offer("language" to tab.id, "이 페이지를 번역할까요?", listOf("번역" to { translate(tab, tab.language, to) }))
    }

    fun translate(tab: Tab, from: String, to: String) {
        notice("번역을 준비하는 중입니다. 처음에는 파일을 받습니다.")
        translator.prepare(from, to) { fine ->
            if (!fine) return@prepare notice("번역에 필요한 파일을 받지 못했습니다")
            tab.translated = to
            tab.frames.toList().forEach { pages.send(it, "translate", to) }
            notice("번역했습니다", "원문 보기") { showOriginal(tab) }
            changed()
        }
    }

    fun showOriginal(tab: Tab) {
        tab.translated = ""
        tab.frames.toList().forEach { pages.send(it, "original", "") }
        changed()
    }

    // Nothing is filled in unless the user taps it.
    fun offerLogin(tab: Tab) {
        val about = "login" to tab.id
        if (tab !== tabs.active || (noticeShown && noticeAbout in listOf("save" to tab.id, about))) return
        when (vault.state) {
            "locked" -> offer(about, "저장한 비밀번호를 쓰려면 금고를 여세요", listOf("금고 열기" to { panel.show("passwords", "fill") }))
            "open" -> {
                val logins = vault.loginsFor(tab.loginOrigin)
                if (logins.isEmpty()) return
                val first = logins.first().user
                offer(about, "저장한 비밀번호가 있습니다", if (logins.size == 1) listOf((first.ifEmpty { "채우기" }) to { fill(tab, first) })
                    else listOf("고르기" to { if (vault.isOpen) panel.show("fill") else panel.show("passwords", "fill") }))
            }
        }
    }

    fun fill(tab: Tab, user: String) {
        if (!vault.isOpen) return panel.show("passwords", "fill") // it locked itself since
        val password = vault.password(tab.loginOrigin, user) ?: return
        pages.fill(tab, user, password)
        filledAt = SystemClock.elapsedRealtime()
        if (noticeShown && noticeAbout == "login" to tab.id) closeNotice()
    }

    // The page gets the focus back about then, in the field that is being filled.
    private var filledAt = 0L
    fun justFilled() = SystemClock.elapsedRealtime() - filledAt < 1500

    fun offerSaving(tab: Tab) {
        val made = tab.made ?: return
        if (tab !== tabs.active) return
        if (vault.isOpen && (made.origin in vault.never || vault.password(made.origin, made.user) == made.password)) {
            tab.made = null
            return
        }
        val again = vault.loginsFor(made.origin).any { it.user == made.user }
        val who = made.user.ifEmpty { Urls.host(made.origin) }
        offer("save" to tab.id, if (again) "$who 의 비밀번호를 바꿀까요?" else "$who 의 비밀번호를 저장할까요?",
            listOf("저장" to { if (vault.isOpen) saveLogin(tab) else panel.show("passwords", "save") }) +
                if (vault.isOpen && !again) listOf("안 함" to { vault.setNever(made.origin, true); tab.made = null }) else emptyList()) { tab.made = null }
    }

    fun saveLogin(tab: Tab) {
        val made = tab.made ?: return
        tab.made = null
        notice(if (vault.save(made.origin, made.user, made.password)) "비밀번호를 저장했습니다" else "비밀번호를 저장하지 못했습니다")
    }

    fun popupBlocked(tab: Tab, origin: String) {
        if (tab !== tabs.active) return
        notice("팝업을 막았습니다", "이 사이트는 허용") { data.setPermission(origin, "popups", true) }
    }

    // ---- questions

    private fun dialog() = AlertDialog.Builder(this, if (dark) android.R.style.Theme_DeviceDefault_Dialog_Alert
        else android.R.style.Theme_DeviceDefault_Light_Dialog_Alert)

    fun ask(title: String, text: String, no: String, yes: String, refused: () -> Unit, agreed: () -> Unit): AlertDialog =
        dialog().setTitle(title).setMessage(text).setNegativeButton(no) { _, _ -> refused() }
            .setPositiveButton(yes) { _, _ -> agreed() }.setOnCancelListener { refused() }.show()

    fun askHttpLogin(host: String, realm: String, refused: () -> Unit, agreed: (String, String) -> Unit) {
        val user = EditText(this).apply { hint = "사용자 이름"; setSingleLine() }
        val password = EditText(this).apply {
            hint = "비밀번호"
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
        }
        val fields = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), 0)
            addView(user)
            addView(password)
        }
        dialog().setTitle("$host 로그인").setMessage(realm.take(200)).setView(fields)
            .setNegativeButton("취소") { _, _ -> refused() }.setOnCancelListener { refused() }
            .setPositiveButton("로그인") { _, _ -> agreed(user.text.toString(), password.text.toString()) }.show()
    }

    private var granted: ((Boolean) -> Unit)? = null
    private val askSystem = registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) { answers ->
        granted?.invoke(answers.values.any { it } && (answers.size < 2 || answers.keys.any { "LOCATION" in it } || answers.values.all { it }))
        granted = null
    }

    private fun names(wanted: List<String>) =
        wanted.mapNotNull { mapOf("camera" to "카메라", "microphone" to "마이크", "location" to "위치")[it] }.joinToString("와 ")

    /** Asks for the site first, and then Android asks for the app. */
    fun permit(tab: Tab, origin: String, wanted: List<String>, answer: (Boolean) -> Unit) {
        if (origin.isEmpty() || tab !== tabs.active || !Urls.acceptsPasswords(origin)) return answer(false)
        val system = wanted.flatMap {
            when (it) {
                "camera" -> listOf(android.Manifest.permission.CAMERA)
                "microphone" -> listOf(android.Manifest.permission.RECORD_AUDIO)
                "location" -> listOf(android.Manifest.permission.ACCESS_COARSE_LOCATION, android.Manifest.permission.ACCESS_FINE_LOCATION)
                else -> emptyList()
            }
        }
        val go = {
            val missing = system.filter { checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
            val location = "location" in wanted && missing.size < 2
            fun told(given: Boolean) {
                answer(given)
                if (!given) notice("이 앱에 ${names(wanted)} 권한이 없습니다", "설정 열기") {
                    startActivity(Intent(android.provider.Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:$packageName")))
                }
            }
            if (missing.isEmpty() || location) answer(true)
            else if (granted != null) answer(false)
            else {
                granted = ::told
                askSystem.launch(missing.toTypedArray())
            }
        }
        val decided = wanted.map { data.permission(origin, it) }
        if (decided.any { it == false }) return answer(false)
        if (decided.all { it == true }) return go()
        ask("${Urls.host(origin)}", "이 사이트에서 ${names(wanted)}를 쓰려고 합니다.", "차단", "허용", {
            if (!tab.private) wanted.forEach { data.setPermission(origin, it, false) }
            answer(false)
        }) {
            if (!tab.private) wanted.forEach { data.setPermission(origin, it, true) }
            go()
        }
    }

    // ---- a long press on something in a page

    class Choice(val icon: String, val label: String, val run: () -> Unit)

    /** For the panel that shows it. |link| may be empty, and so may |picture|. */
    class LinkMenu(val title: String, val link: String, val picture: String, val choices: List<Choice>)
    var linkMenu: LinkMenu? = null

    fun showLinkMenu(tab: Tab, web: WebView): Boolean {
        val hit = web.hitTestResult
        val about = hit.extra
        when (hit.type) {
            WebView.HitTestResult.PHONE_TYPE, WebView.HitTestResult.EMAIL_TYPE -> {
                if (about.isNullOrEmpty()) return false
                contactMenu(tab, about, hit.type == WebView.HitTestResult.PHONE_TYPE)
                return true
            }
        }
        val image = about.takeIf { hit.type == WebView.HitTestResult.IMAGE_TYPE || hit.type == WebView.HitTestResult.SRC_IMAGE_ANCHOR_TYPE }
        if (hit.type != WebView.HitTestResult.SRC_ANCHOR_TYPE && image == null) return false
        // The link around an image is only told on request.
        val answer = Handler(Looper.getMainLooper()) { message: Message ->
            linkMenu(tab, message.data.getString("url")?.takeIf { Urls.isWeb(it) }, message.data.getString("title").orEmpty(), image)
            true
        }.obtainMessage()
        web.requestFocusNodeHref(answer)
        return true
    }

    private fun showChoices(title: String, link: String, picture: String, choices: List<Choice>) {
        if (choices.isEmpty()) return
        linkMenu = LinkMenu(title, link, picture, choices)
        panel.show("link")
    }

    private fun contactMenu(tab: Tab, who: String, phone: Boolean) = showChoices(who, "", "", if (phone) listOf(
        Choice("phone", "전화 걸기") { openOutside(tab, "tel:" + Uri.encode(who), true) },
        Choice("mail", "문자 보내기") { openOutside(tab, "sms:" + Uri.encode(who), true) },
        Choice("copy", "전화번호 복사") { copy(who) },
    ) else listOf(
        Choice("mail", "메일 보내기") { openOutside(tab, "mailto:" + Uri.encode(who, "@"), true) },
        Choice("copy", "메일 주소 복사") { copy(who) },
    ))

    private fun openBehind(url: String, from: Tab) {
        val opened = newTab(url, from.private, from)
        notice("새 탭에서 열었습니다", "이동") { if (opened in tabs.all) select(opened) }
    }

    private fun linkMenu(tab: Tab, link: String?, title: String, image: String?) {
        val name = title.trim().replace(Regex("\\s+"), " ")
        val choices = mutableListOf<Choice>()
        fun add(icon: String, label: String, run: () -> Unit) { choices += Choice(icon, label, run) }
        if (link != null) {
            add("plus", "새 탭에서 열기") { openBehind(link, tab) }
            if (tab.group == 0 && !tab.isNew) add("spaces", "그룹으로 묶어 열기") {
                tab.group = tabs.group("", COLORS[tabs.groups.size % COLORS.size]).id
                openBehind(link, tab)
                tabs.save()
            }
            if (canBePrivate && !tab.private) add("mask", "시크릿 탭에서 열기") { select(newTab(link, true)) }
            add("copy", "링크 주소 복사") { copy(link) }
            if (name.isNotEmpty() && name != link) add("text", "링크 글자 복사") { copy(name) }
            add("share", "링크 공유") { share(link, name) }
            if (this.link.linked && !tab.private) add("computer", "PC로 보내기") { sendToComputer(link, name) }
            if (tab.isNew) add("edit", "바로가기 편집") { panel.show("shortcuts") }
            else add("download", "링크 내려받기") { downloads.start(tab, link, tab.web?.settings?.userAgentString, null, null) }
        }
        if (image != null) {
            val web = Urls.isWeb(image)
            if (web) add("image", "이미지를 새 탭에서 열기") { openBehind(image, tab) }
            if (web && data.text("searchEngine") == "google") add("search", "이 이미지로 검색") {
                select(newTab("https://lens.google.com/uploadbyurl?url=" + Uri.encode(image), tab.private, tab))
            }
            if (web || image.startsWith("data:image/")) {
                add("copy", "이미지 복사") { downloads.picture(tab, image) { uri, _ -> copyPicture(uri) } }
                add("share", "이미지 공유") { downloads.picture(tab, image, ::sharePicture) }
            }
            add("download", "이미지 내려받기") { downloads.start(tab, image, tab.web?.settings?.userAgentString, null, Downloads.pictureType(image)) }
        }
        showChoices(name.ifEmpty { Urls.host(link ?: image).ifEmpty { "이미지" } }, link.orEmpty(), image.orEmpty(), choices)
    }

    // ---- the computer (Link)

    fun sendToComputer(url: String, title: String) =
        notice(if (link.sendPage(url, title)) "PC로 보냈습니다" else "이 페이지는 보낼 수 없습니다")

    private var arrived = mutableListOf<Tab>()

    /** Pages wait behind the one the user is on. */
    fun openFromComputer(url: String, title: String) {
        if (noticeAbout != ARRIVED) arrived.clear()
        arrived += newTab(url, false).also { it.title = title }
        offer(ARRIVED, if (arrived.size == 1) "PC에서 보냄: ${title.ifBlank { Urls.host(url) }}" else "PC에서 페이지 ${arrived.size}개를 보냈습니다",
            listOf("보기" to { arrived.lastOrNull { it in tabs.all }?.let(::select) }))
        handler.postDelayed(hideNotice, 10_000)
    }

    /** The user decides, and an own vault is not lost by a slip of the finger. */
    fun replaceVault(text: String, done: () -> Unit) {
        if (data.flag("remote")) {
            panel.close()
            return notice("컴퓨터에서 조종하는 동안에는 쓸 수 없습니다")
        }
        if (!vault.isVault(text)) return done()
        val take = {
            if (vault.state != "none") vault.destroy()
            val fine = vault.adopt(text)
            if (fine) {
                done()
                panel.show("passwords") // to open it
            } else {
                panel.close()
                notice("금고를 가져오지 못했습니다")
            }
        }
        if (vault.state == "none") take()
        else ask("금고를 바꿀까요?", "이 폰에 이미 금고가 있습니다. PC의 금고로 바꾸면 이 폰에만 저장한 비밀번호는 사라집니다.", "취소", "바꾸기", {}, take)
    }

    fun openTailscale() {
        val app = packageManager.getLaunchIntentForPackage(TAILSCALE)
            ?: Intent(Intent.ACTION_VIEW, Uri.parse("market://details?id=$TAILSCALE"))
        try {
            startActivity(app)
        } catch (_: android.content.ActivityNotFoundException) {
            notice("Tailscale을 열지 못했습니다")
        }
    }

    // ---- what the phone does for us

    fun copy(text: String, secret: Boolean = false) {
        val clip = ClipData.newPlainText("", text)
        if (secret) clip.description.extras = PersistableBundle().apply { putBoolean("android.content.extra.IS_SENSITIVE", true) }
        val clipboard = getSystemService(ClipboardManager::class.java)
        clipboard.setPrimaryClip(clip)
        if (secret) handler.postDelayed({
            // Android lets only the app in front look, so a copy made since cannot always be told apart.
            val now = clipboard.primaryClipDescription
            if (now == null || now.hasMimeType(ClipDescription.MIMETYPE_TEXT_PLAIN) && now.extras?.getBoolean("android.content.extra.IS_SENSITIVE") == true) clipboard.clearPrimaryClip()
        }, 30_000)
        if (Build.VERSION.SDK_INT < 33) Toast.makeText(this, "복사했습니다", Toast.LENGTH_SHORT).show()
    }

    private fun copyPicture(uri: Uri) {
        getSystemService(ClipboardManager::class.java).setPrimaryClip(ClipData.newUri(contentResolver, "", uri))
        if (Build.VERSION.SDK_INT < 33) Toast.makeText(this, "복사했습니다", Toast.LENGTH_SHORT).show()
    }

    private fun sharePicture(uri: Uri, type: String) {
        val send = Intent(Intent.ACTION_SEND).setType(type).putExtra(Intent.EXTRA_STREAM, uri).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        send.clipData = ClipData.newUri(contentResolver, "", uri) // shows it in the list of apps
        startActivity(Intent.createChooser(send, null))
    }

    /**
     * What is in the clipboard: "link", "text" or nothing that can be opened. Only
     * its description is looked at: Android tells the user when its text is read.
     */
    fun copied(): String {
        val about = getSystemService(ClipboardManager::class.java).primaryClipDescription ?: return ""
        if (!about.hasMimeType("text/*") || about.extras?.getBoolean("android.content.extra.IS_SENSITIVE") == true) return ""
        if (System.currentTimeMillis() - about.timestamp > 60 * 60_000) return ""
        if (Build.VERSION.SDK_INT < 31 || about.classificationStatus != ClipDescription.CLASSIFICATION_COMPLETE) return "text"
        return if (about.getConfidenceScore(TextClassifier.TYPE_URL) > .7f) "link" else "text"
    }

    fun openCopied(tab: Tab) {
        val text = getSystemService(ClipboardManager::class.java).primaryClip?.getItemAt(0)?.coerceToText(this)?.toString().orEmpty().trim().take(4000)
        if (text.isEmpty()) return notice("복사한 글이 없습니다")
        openTyped(tab, Regex("https?://\\S+").find(text)?.value ?: text)
    }

    fun share(url: String, title: String) = startActivity(Intent.createChooser(Intent(Intent.ACTION_SEND).setType("text/plain")
        .putExtra(Intent.EXTRA_TEXT, url).putExtra(Intent.EXTRA_SUBJECT, title), null))

    fun print(tab: Tab) {
        val name = tab.title.ifBlank { Urls.host(tab.url) }
        tab.web?.let { getSystemService(PrintManager::class.java).print(name, it.createPrintDocumentAdapter(name), PrintAttributes.Builder().build()) }
    }

    fun addToHome(tab: Tab) {
        val manager = getSystemService(ShortcutManager::class.java)
        if (!manager.isRequestPinShortcutSupported) return notice("이 홈 화면에는 추가할 수 없습니다")
        val icon = tab.web?.favicon?.let { android.graphics.drawable.Icon.createWithBitmap(Bitmap.createScaledBitmap(it, 192, 192, true)) }
            ?: android.graphics.drawable.Icon.createWithResource(this, R.mipmap.ic_launcher)
        manager.requestPinShortcut(ShortcutInfo.Builder(this, tab.url.take(200)).setShortLabel(tab.title.ifBlank { Urls.host(tab.url) }.take(40))
            .setIcon(icon).setIntent(Intent(Intent.ACTION_VIEW, Uri.parse(tab.url), this, MainActivity::class.java)).build(), null)
    }

    private val askRole = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { changed() }
    val isDefault get() = getSystemService(RoleManager::class.java).isRoleHeld(RoleManager.ROLE_BROWSER)
    fun becomeDefault() {
        if (!isDefault) askRole.launch(getSystemService(RoleManager::class.java).createRequestRoleIntent(RoleManager.ROLE_BROWSER))
    }

    private var where: ((Uri) -> Unit)? = null
    private var nowhere: (() -> Unit)? = null
    private val askWhere = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
        result.data?.data?.takeIf { result.resultCode == RESULT_OK }?.let { where?.invoke(it) } ?: nowhere?.invoke()
        where = null
        nowhere = null
    }

    fun chooseWhere(name: String, type: String, refused: () -> Unit = {}, then: (Uri) -> Unit) {
        nowhere?.invoke()
        where = then
        nowhere = refused
        askWhere.launch(Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType(type).putExtra(Intent.EXTRA_TITLE, name))
    }

    fun chooseFile(then: (Uri) -> Unit) {
        nowhere?.invoke()
        nowhere = null
        where = then
        askWhere.launch(Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"))
    }

    // Files a page asks for, or a picture taken for it.
    private var files: ValueCallback<Array<Uri>>? = null
    private var photo: Uri? = null
    private val askFiles = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
        val clip = result.data?.clipData
        val chosen = when {
            result.resultCode != Activity.RESULT_OK -> null
            clip != null -> Array(clip.itemCount) { clip.getItemAt(it).uri }
            result.data?.data != null -> arrayOf(result.data!!.data!!)
            else -> photo?.let { arrayOf(it) }
        }
        // Never one of our own files: the vault is one.
        val own = "$packageName.files"
        files?.onReceiveValue(chosen?.filter { it.scheme == "content" && (it.authority != own || it == photo) }?.toTypedArray())
        files = null
        photo = null
    }

    fun chooseFiles(callback: ValueCallback<Array<Uri>>, params: WebChromeClient.FileChooserParams, asked: Boolean = false) {
        if (!asked) files?.onReceiveValue(null)
        files = callback
        val types = params.acceptTypes.filter { it.isNotBlank() }
        val open = Intent(Intent.ACTION_GET_CONTENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
            .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, params.mode == WebChromeClient.FileChooserParams.MODE_OPEN_MULTIPLE)
        val mimes = types.map { if (it.startsWith(".")) android.webkit.MimeTypeMap.getSingleton().getMimeTypeFromExtension(it.drop(1)) else it }
        if (mimes.isNotEmpty() && null !in mimes) open.putExtra(Intent.EXTRA_MIME_TYPES, mimes.toTypedArray())
        val chooser = Intent.createChooser(open, null)
        val pictures = types.any { it.startsWith("image/") || it in listOf(".jpg", ".jpeg", ".png") }
        // With CAMERA in the manifest Android wants it granted even for the camera app.
        val may = checkSelfPermission(android.Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED
        if (pictures && !may && granted == null && !asked) {
            granted = { if (files === callback) chooseFiles(callback, params, true) }
            return askSystem.launch(arrayOf(android.Manifest.permission.CAMERA))
        }
        if (pictures && may) {
            val file = File(cacheDir, "camera").apply { deleteRecursively(); mkdirs() }.resolve("${System.currentTimeMillis()}.jpg")
            photo = FileProvider.getUriForFile(this, "$packageName.files", file)
            val camera = Intent(MediaStore.ACTION_IMAGE_CAPTURE).putExtra(MediaStore.EXTRA_OUTPUT, photo)
                .addFlags(Intent.FLAG_GRANT_WRITE_URI_PERMISSION or Intent.FLAG_GRANT_READ_URI_PERMISSION)
            chooser.putExtra(Intent.EXTRA_INITIAL_INTENTS, arrayOf(camera))
        }
        try {
            askFiles.launch(chooser)
        } catch (_: Exception) {
            files = null
            callback.onReceiveValue(null)
        }
    }

    private var fullscreen: View? = null
    private var fullscreenDone: WebChromeClient.CustomViewCallback? = null

    fun enterFullscreen(view: View, done: WebChromeClient.CustomViewCallback) {
        if (fullscreen != null) return done.onCustomViewHidden()
        fullscreen = view
        fullscreenDone = done
        view.setBackgroundColor(0xff000000.toInt())
        (window.decorView as ViewGroup).addView(view, FrameLayout.LayoutParams(-1, -1))
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        WindowCompat.getInsetsController(window, view).apply {
            systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            hide(WindowInsetsCompat.Type.systemBars())
        }
    }

    fun leaveFullscreen() {
        val view = fullscreen ?: return
        fullscreen = null
        (window.decorView as ViewGroup).removeView(view)
        window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        WindowCompat.getInsetsController(window, root).show(WindowInsetsCompat.Type.systemBars())
        fullscreenDone?.onCustomViewHidden()
        fullscreenDone = null
    }

    // ---- finding on the page

    fun openFind() {
        showBars(false)
        Motion.appear(findBar, dp(12).toFloat())
        findText.requestFocus()
        findText.selectAll()
        handler.postDelayed({ getSystemService(InputMethodManager::class.java).showSoftInput(findText, 0) }, 100)
    }

    fun showFound(tab: Tab, at: Int, count: Int) {
        if (tab === tabs.active) findCount.text = if (findText.text.isEmpty()) "" else if (count == 0) "없음" else "${at + 1}/$count"
    }

    private fun closeFind() {
        if (findBar.visibility != View.VISIBLE) return
        hideKeyboard()
        Motion.vanish(findBar, dp(12).toFloat())
        findText.setText("")
        tabs.active?.web?.apply { clearMatches(); requestFocus() }
    }

    // ---- settings that do something

    /** Of the browser itself. The panel sees to its own. */
    private fun resizeBars() {
        closeFind()
        closeNotice()
        buildBars()
        applyInsets()
        paint()
    }

    fun applySetting(key: String) {
        when (key) {
            "theme" -> applyTheme()
            "searchEngine" -> startChanged()
            "textSize" -> tabs.all.forEach { tab -> tab.web?.let { pages.applySettings(tab, it) } }
            "uiSize" -> resizeBars()
            "addressBottom" -> arrange()
            "fixToolbar", "fixAddress" -> showBars()
            "toolbar" -> {
                fillToolbar()
                paintIcons(buttons)
            }
            "lockVault" -> vault.lockAfter = data.number(key)
            "remote" -> applyRemote()
            "autoUpdate" -> updater.automatic(data.flag(key))
        }
        changed()
    }

    /**
     * Lets a computer connected by USB drive the tabs (Chrome DevTools Protocol,
     * by way of adb). Such a computer can look into every page of the app, so
     * there are no passwords and no private tabs meanwhile.
     */
    private fun applyRemote() {
        val on = data.flag("remote")
        if (on) {
            vault.lock()
            closeTabs(tabs.all.filter { it.private })
        } else {
            closeTabs(tabs.all.filter { it.agent })
        }
        WebView.setWebContentsDebuggingEnabled(on || BuildConfig.DEBUG)
    }

    fun clearData(what: Set<String>, since: Long) {
        if ("history" in what) {
            data.clearHistory(since)
            tabs.closed.clear()
        }
        if ("cookies" in what) {
            android.webkit.CookieManager.getInstance().removeAllCookies(null)
            WebStorage.getInstance().deleteAllData()
            if (WebViewFeature.isFeatureSupported(WebViewFeature.DELETE_BROWSING_DATA)) WebStorageCompat.deleteBrowsingData(WebStorage.getInstance()) {}
        }
        if ("cache" in what) panel.view.clearCache(true)
        if ("permissions" in what) {
            data.permissions.clear()
            data.save()
        }
        notice("지웠습니다")
    }

    fun clearSite(origin: String) {
        val done = { notice("이 사이트의 데이터를 지웠습니다"); tabs.active?.web?.reload(); Unit }
        val host = Urls.host(origin).substringBefore(':')
        if (WebViewFeature.isFeatureSupported(WebViewFeature.DELETE_BROWSING_DATA)) {
            WebStorageCompat.deleteBrowsingDataForSite(WebStorage.getInstance(), host) { runOnUiThread(done) }
        } else {
            val jar = android.webkit.CookieManager.getInstance()
            for (cookie in jar.getCookie(origin).orEmpty().split(';')) {
                val name = cookie.substringBefore('=').trim()
                for (domain in listOf("", "; Domain=$host")) jar.setCookie(origin, "$name=; Max-Age=0; Path=/$domain")
            }
            WebStorage.getInstance().deleteOrigin(origin)
            done()
        }
    }

    fun engine(): String = WebViewCompat.getCurrentWebViewPackage(this)?.let { "${it.packageName} ${it.versionName}" } ?: "없음"

    /** A panel is in front: what is behind it is not for screen readers. */
    fun coverWindow(on: Boolean) {
        column.importantForAccessibility =
            if (on) View.IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS else View.IMPORTANT_FOR_ACCESSIBILITY_AUTO
    }

    /** While a panel shows passwords nothing else may see the screen. */
    fun hideFromScreenshots(on: Boolean) {
        val flag = WindowManager.LayoutParams.FLAG_SECURE
        if (on) window.addFlags(flag) else window.clearFlags(flag)
    }

    override fun onKeyShortcut(keyCode: Int, event: KeyEvent): Boolean = shortcut(keyCode, event) || super.onKeyShortcut(keyCode, event)

    // For keyboards, as on the desktop.
    private fun shortcut(key: Int, event: KeyEvent): Boolean {
        if (!event.isCtrlPressed) return false
        val tab = tabs.active ?: return false
        when (key) {
            KeyEvent.KEYCODE_T -> if (event.isShiftPressed) reopen() else select(newTab(Urls.NEW_TAB, tab.private))
            KeyEvent.KEYCODE_N -> if (event.isShiftPressed && canBePrivate) select(newTab(Urls.NEW_TAB, true)) else return false
            KeyEvent.KEYCODE_W -> if (closeTab(tab) > 0) notice("탭을 닫았습니다", "되돌리기") { undoClose() }
            KeyEvent.KEYCODE_L -> editAddress()
            KeyEvent.KEYCODE_F -> openFind()
            KeyEvent.KEYCODE_R -> reload(tab)
            KeyEvent.KEYCODE_TAB -> tabs.shown(tab.private).let { same ->
                select(same[(same.indexOf(tab) + if (event.isShiftPressed) same.size - 1 else 1) % same.size])
            }
            else -> return false
        }
        return true
    }

    companion object {
        private const val TAILSCALE = "com.tailscale.ipn"
        private val COLORS = listOf("blue", "red", "yellow", "green", "pink", "purple", "cyan", "orange", "grey")
        private const val ARRIVED = "pages from the computer"

        private var front = false
        private var inUse: () -> Boolean = { false }

        /** Replacing the app now would take something from the user. */
        val busy get() = front || inUse()
    }
}
