package kr.thuthi.browser

import android.animation.AnimatorInflater
import android.view.View
import android.view.ViewPropertyAnimator
import android.view.animation.PathInterpolator

/** The buttons there are for the toolbar at the bottom. Their icons are in ui/mobile/panel.js. */
object Toolbar {
    class Button(val icon: String, val label: String)

    const val MOST = 7
    val BUTTONS = linkedMapOf(
        "back" to Button("back", "뒤로"),
        "forward" to Button("forward", "앞으로"),
        "newTab" to Button("plus", "새 탭"),
        "tabs" to Button("tab", "탭"),
        "menu" to Button("menu", "메뉴"),
        "home" to Button("home", "시작 페이지"),
        "reload" to Button("reload", "새로 고침"),
        "star" to Button("star", "즐겨찾기 추가"),
        "favorites" to Button("favorites", "즐겨찾기"),
        "history" to Button("history", "방문 기록"),
        "downloads" to Button("download", "다운로드"),
        "passwords" to Button("key", "비밀번호"),
        "pc" to Button("computer", "PC"),
        "share" to Button("share", "공유"),
        "find" to Button("search", "페이지에서 찾기"),
        "translate" to Button("translate", "번역"),
        "desktop" to Button("desktop", "PC 화면"),
        "private" to Button("mask", "시크릿 탭"),
        "top" to Button("top", "맨 위로"),
    )

    /** Without the menu there would be no way back to the settings. */
    fun valid(value: String): Boolean {
        val ids = value.split(',')
        return "menu" in ids && ids.size <= MOST && ids.all { it in BUTTONS } && ids.distinct().size == ids.size
    }
}

/** Movement that is the same everywhere. Android's setting to remove animations ends all of it at once. */
object Motion {
    const val FAST = 160L
    val ease = PathInterpolator(.2f, 0f, 0f, 1f)

    fun of(view: View): ViewPropertyAnimator = view.animate().setDuration(FAST).setInterpolator(ease).withEndAction(null)

    fun appear(view: View, from: Float) {
        view.animate().cancel()
        if (view.visibility != View.VISIBLE) {
            view.visibility = View.VISIBLE
            view.alpha = 0f
            view.translationY = from
        }
        of(view).alpha(1f).translationY(0f)
    }

    fun vanish(view: View, to: Float) {
        if (view.visibility != View.VISIBLE) return
        of(view).alpha(0f).translationY(to).withEndAction {
            view.visibility = View.GONE
            view.alpha = 1f
            view.translationY = 0f
        }
    }

    /** Buttons give way under the finger. */
    fun press(view: View) {
        view.stateListAnimator = AnimatorInflater.loadStateListAnimator(view.context, R.animator.press)
    }
}
