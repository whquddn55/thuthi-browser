package kr.thuthi.browser

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.view.HapticFeedbackConstants
import android.view.MotionEvent
import android.view.VelocityTracker
import android.view.View
import android.view.ViewConfiguration
import android.webkit.WebView
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import kotlin.math.abs

/** The page of a tab. It notices when it is pulled down although it is at its top. */
@SuppressLint("ViewConstructor")
class PageView(context: Context, private val pull: Pull) : WebView(context) {
    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(event: MotionEvent): Boolean {
        pull.touched(this, event)
        return super.onTouchEvent(event)
    }

    override fun onOverScrolled(scrollX: Int, scrollY: Int, clampedX: Boolean, clampedY: Boolean) {
        super.onOverScrolled(scrollX, scrollY, clampedX, clampedY)
        if (clampedY && scrollY <= 0) pull.reachedTop(this)
    }
}

/**
 * Pulling a page down at its top loads it again. What a page scrolls or moves
 * itself (lists, maps, sheets) never comes here, or is found out by asking it.
 */
class Pull(private val app: MainActivity) {
    private enum class State { NO, MAYBE, ASKED, PULLED }

    /** A round thing with an arrow. It is only there while it is needed. */
    val mark = ImageView(app).apply {
        visibility = View.GONE
        importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
        scaleType = ImageView.ScaleType.FIT_CENTER
        elevation = app.dp(4).toFloat()
    }
    private var state = State.NO
    private var startX = 0f
    private var startY = 0f
    private var x = 0f
    private var y = 0f
    private var from = 0f // where the finger was when the page could not go further
    private var number = 0
    private var enough = false

    fun touched(page: PageView, event: MotionEvent) {
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                end(page)
                startX = event.x
                startY = event.y
                if (page.scrollY <= 0 && app.canPull(page)) state = State.MAYBE
            }
            // Two fingers make it larger or smaller.
            MotionEvent.ACTION_POINTER_DOWN, MotionEvent.ACTION_CANCEL -> end(page)
            MotionEvent.ACTION_UP -> {
                val go = state == State.PULLED && enough
                if (go) turn()
                end(page)
                if (go) app.reload(page)
            }
        }
        x = event.x
        y = event.y
        // Someone who scrolls back to the top is not pulling.
        if (state != State.NO && page.scrollY > 0) end(page)
        if (state == State.PULLED) follow()
    }

    fun reachedTop(page: PageView) {
        if (state != State.MAYBE || y - startY <= abs(x - startX)) return
        state = State.ASKED
        from = y
        // Without this the page would be stretched as well.
        page.overScrollMode = View.OVER_SCROLL_NEVER
        val mine = ++number
        @Suppress("DEPRECATION")
        page.evaluateJavascript("$ASK(${startX / page.scale}, ${startY / page.scale})") {
            if (mine != number || state != State.ASKED) return@evaluateJavascript
            if (it != "true") return@evaluateJavascript end(page)
            state = State.PULLED
            show()
            follow()
        }
    }

    private fun end(page: PageView) {
        if (state == State.ASKED || state == State.PULLED) page.overScrollMode = View.OVER_SCROLL_ALWAYS
        if (state == State.PULLED && !enough) Motion.of(mark).translationY(-size).alpha(0f).withEndAction { mark.visibility = View.GONE }
        state = State.NO
        enough = false
        ++number
    }

    private var size = 0f
    private val whole get() = size * 1.6f

    private fun show() {
        size = app.bar(40).toFloat()
        mark.animate().cancel()
        mark.layoutParams = FrameLayout.LayoutParams(size.toInt(), size.toInt(), Gravity.CENTER_HORIZONTAL or Gravity.TOP)
        val inside = app.bar(9)
        mark.setPadding(inside, inside, inside, inside)
        mark.background = GradientDrawable().apply {
            shape = GradientDrawable.OVAL
            setColor(app.color("raised"))
            setStroke(app.dp(1), app.color("line"))
        }
        mark.setImageDrawable(Icon(app, Icon.RELOAD, app.color("muted")))
        mark.scaleX = 1f
        mark.scaleY = 1f
        mark.visibility = View.VISIBLE
    }

    /** Half as fast as the finger, and slower still when it is far enough. */
    private fun follow() {
        val by = ((y - from) / 2).coerceAtLeast(0f)
        val now = by >= whole
        if (now != enough) {
            enough = now
            (mark.drawable as Icon).tint(app.color(if (now) "accent" else "muted"))
            if (now) mark.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
        }
        mark.translationY = -size + if (now) whole + (by - whole) / 4 else by
        mark.alpha = (by / (whole / 2)).coerceAtMost(1f)
        mark.rotation = by / whole * 270
    }

    /** It turns once while the page starts to load. After that the line below the address tells. */
    private fun turn() {
        Motion.of(mark).translationY(whole - size).rotationBy(360f).setDuration(500).withEndAction {
            Motion.of(mark).scaleX(.5f).scaleY(.5f).alpha(0f).withEndAction { mark.visibility = View.GONE }
        }
    }

    private companion object {
        /**
         * Whether what lies under the finger is the page itself: not a list, a map or
         * a sheet in it, and nothing that says it does not want to be pulled.
         */
        const val ASK = """((x, y) => {
            const view = visualViewport, wide = innerWidth, high = innerHeight;
            const held = (e) => /contain|none/.test(getComputedStyle(e).overscrollBehaviorY);
            if ([document.documentElement, document.body].some((e) => e && held(e))) return false;
            for (let e = document.elementFromPoint(x + view.offsetLeft, y + view.offsetTop); e; e = e.parentElement || e.getRootNode().host) {
                if (e === document.body || e === document.documentElement) break;
                const style = getComputedStyle(e);
                if (style.position === 'fixed') return false;
                const scrolls = /auto|scroll/.test(style.overflowY) && e.scrollHeight > e.clientHeight + 1;
                if (!scrolls && e.localName !== 'iframe') continue;
                if (held(e) || e.clientWidth < wide * .9 || e.clientHeight < high * .7) return false;
            }
            return true;
        })"""
    }
}

/**
 * A bar that can be swiped: sideways, and towards the page. Its buttons and its
 * text only hear of touches that are neither.
 */
@SuppressLint("ViewConstructor")
class SwipeBar(context: Context) : LinearLayout(context) {
    private enum class Way { NONE, SIDE, PAGE, OTHER }

    var ready: () -> Boolean = { false }
    var pageIsBelow: () -> Boolean = { true }
    var sideways: (by: Float) -> Unit = {}
    var released: (by: Float, speed: Float) -> Unit = { _, _ -> }
    var towardsPage: () -> Unit = {}

    private val slop = ViewConfiguration.get(context).scaledTouchSlop
    private var way = Way.NONE
    private var startX = 0f
    private var startY = 0f
    private var speed: VelocityTracker? = null

    private fun track(event: MotionEvent): Boolean {
        // Of the screen, as the bar itself may move.
        val x = event.rawX
        val y = event.rawY
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                way = if (ready()) Way.NONE else Way.OTHER
                startX = x
                startY = y
                speed?.recycle()
                speed = VelocityTracker.obtain()
            }
            MotionEvent.ACTION_POINTER_DOWN -> if (way == Way.NONE) way = Way.OTHER
            MotionEvent.ACTION_MOVE -> {
                val across = x - startX
                val along = (y - startY) * if (pageIsBelow()) 1 else -1
                if (way == Way.NONE) {
                    if (abs(across) > slop && abs(across) > abs(along) * 1.5f) {
                        way = Way.SIDE
                        startX = x
                    } else if (along > slop * 2 && along > abs(across) * 1.5f) {
                        way = Way.PAGE
                        towardsPage()
                    } else if (abs(along) > slop * 3) way = Way.OTHER
                }
                if (way == Way.SIDE) sideways(x - startX)
            }
        }
        speed?.addMovement(event)
        if (event.actionMasked == MotionEvent.ACTION_UP || event.actionMasked == MotionEvent.ACTION_CANCEL) {
            if (way == Way.SIDE) {
                speed?.computeCurrentVelocity(1000)
                val done = event.actionMasked == MotionEvent.ACTION_UP
                released(if (done) x - startX else 0f, if (done) speed?.xVelocity ?: 0f else 0f)
            }
            speed?.recycle()
            speed = null
        }
        return way == Way.SIDE || way == Way.PAGE
    }

    override fun onInterceptTouchEvent(event: MotionEvent) = track(event)

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(event: MotionEvent): Boolean {
        // Between the buttons nobody else has heard of it; the start came by above.
        if (event.actionMasked != MotionEvent.ACTION_DOWN) track(event)
        return true
    }
}
