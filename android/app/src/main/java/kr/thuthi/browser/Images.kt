package kr.thuthi.browser

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.ColorFilter
import android.graphics.Matrix
import android.graphics.Paint
import android.graphics.Path
import android.graphics.PixelFormat
import android.graphics.drawable.Drawable
import android.util.Base64
import androidx.core.graphics.PathParser
import java.io.ByteArrayOutputStream

object Images {
    fun dataUrl(bitmap: Bitmap, size: Int): String {
        val small = Bitmap.createScaledBitmap(bitmap, size, size, true)
        val out = ByteArrayOutputStream()
        small.compress(Bitmap.CompressFormat.PNG, 100, out)
        return "data:image/png;base64," + Base64.encodeToString(out.toByteArray(), Base64.NO_WRAP)
    }

    fun jpegUrl(bitmap: Bitmap): String {
        val out = ByteArrayOutputStream()
        bitmap.compress(Bitmap.CompressFormat.JPEG, 70, out)
        return "data:image/jpeg;base64," + Base64.encodeToString(out.toByteArray(), Base64.NO_WRAP)
    }

    /** The icons of the panels, by name. */
    fun icons(js: String): Map<String, String> =
        Regex("(\\w+): '(M[^']+)'").findAll(js.substringAfter("const PATHS = {").substringBefore("};")).associate { it.groupValues[1] to "18|" + it.groupValues[2] }

    /** From tokens.css, so that the bars and the pages cannot differ. */
    fun tokens(css: String, dark: Boolean): Map<String, Int> =
        Regex("--([\\w-]+): light-dark\\((#[0-9a-f]{6}), (#[0-9a-f]{6})\\)").findAll(css).associate {
            it.groupValues[1] to android.graphics.Color.parseColor(it.groupValues[if (dark) 3 else 2])
        }
}

/** A line icon, drawn on 20 by 20 like the ones of the desktop toolbar; "18|" in front is for those of the panels. */
class Icon(context: Context, data: String, color: Int) : Drawable() {
    private val path: Path = PathParser.createPathFromPathData(data.removePrefix("18|"))
    private val grid = if (data.startsWith("18|")) 18f else 20f
    private val scaled = Path()
    private val size = (22 * context.resources.displayMetrics.density).toInt()
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.ROUND
        strokeJoin = Paint.Join.ROUND
        this.color = color
    }

    override fun draw(canvas: Canvas) {
        val scale = bounds.width() / grid
        paint.strokeWidth = 1.5f * bounds.width() / 20f
        path.transform(Matrix().apply {
            setScale(scale, scale)
            postTranslate(bounds.left.toFloat(), bounds.top.toFloat())
        }, scaled)
        canvas.drawPath(scaled, paint)
    }

    fun tint(color: Int) {
        if (paint.color == color) return
        paint.color = color
        invalidateSelf()
    }

    override fun getIntrinsicWidth() = size
    override fun getIntrinsicHeight() = size
    override fun setAlpha(alpha: Int) { paint.alpha = alpha }
    override fun setColorFilter(filter: ColorFilter?) { paint.colorFilter = filter }
    @Deprecated("Deprecated in Java")
    override fun getOpacity() = PixelFormat.TRANSLUCENT

    companion object {
        const val RELOAD = "M15.8 10a5.8 5.8 0 1 1-1.7-4.1M14.4 2.8v3.4h-3.4"
        const val STOP = "M5 5l10 10M15 5L5 15"
        const val LOCK = "M6 9V6.8a4 4 0 0 1 8 0V9M5 9h10v7.5H5z"
        const val INFO = "M10 3a7 7 0 1 0 0 14a7 7 0 1 0 0-14M10 9.2v4.3M10 6.6v.1"
        const val SEARCH = "M8.7 3.5a5.2 5.2 0 1 0 0 10.4a5.2 5.2 0 1 0 0-10.4M12.7 12.7L17 17"
        const val UP = "M4.5 12.5L10 7l5.5 5.5"
        const val DOWN = "M4.5 7.5L10 13l5.5-5.5"
        const val MASK = "M3 9.5h14M5.5 9.5l1.3-5h6.4l1.3 5M6.5 11.8a2.2 2.2 0 1 0 0 4.4a2.2 2.2 0 1 0 0-4.4M13.5 11.8a2.2 2.2 0 1 0 0 4.4a2.2 2.2 0 1 0 0-4.4M8.7 13.6q1.3-.8 2.6 0"
    }
}
