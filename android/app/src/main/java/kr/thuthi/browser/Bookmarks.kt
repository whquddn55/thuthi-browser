package kr.thuthi.browser

/** Favorites in the HTML file every browser can write and read. */
object Bookmarks {
    private val options = setOf(RegexOption.IGNORE_CASE, RegexOption.DOT_MATCHES_ALL)
    private val token = Regex("<H3([^>]*)>(.*?)</H3>|<A\\s([^>]*)>(.*?)</A>|<(/?)DL[^>]*>", options)
    private val tag = Regex("<[^>]*>")
    private val href = Regex("\\bHREF=\"([^\"]*)\"", options)
    private val icon = Regex("\\bICON=\"(data:image/[^\"]*)\"", options)

    private fun unescape(text: String) = text.replace("&lt;", "<").replace("&gt;", ">")
        .replace("&quot;", "\"").replace("&#39;", "'").replace("&amp;", "&")

    private fun escape(text: String) = text.replace("&", "&amp;").replace("<", "&lt;")
        .replace(">", "&gt;").replace("\"", "&quot;")

    fun read(html: String): List<Favorite> {
        val items = mutableListOf<Favorite>()
        val open = mutableListOf<Int>()
        var announced = -1 // the folder whose list comes next
        var next = 1
        for (m in token.findAll(html)) {
            if (m.groups[1] != null) {
                // The favorites bar is where everything goes already.
                if (m.groupValues[1].contains("PERSONAL_TOOLBAR_FOLDER", true)) {
                    announced = 0
                    continue
                }
                val title = unescape(m.groupValues[2].replace(tag, "")).trim()
                items += Favorite(next, open.lastOrNull() ?: 0, true, title)
                announced = next++
            } else if (m.groups[3] != null) {
                val url = unescape(href.find(m.groupValues[3])?.groupValues?.get(1) ?: "")
                if (!Urls.isWeb(url)) continue
                val title = unescape(m.groupValues[4].replace(tag, "")).trim().ifEmpty { url }
                val image = icon.find(m.groupValues[3])?.groupValues?.get(1) ?: ""
                items += Favorite(next++, open.lastOrNull() ?: 0, false, title, url,
                    if (image.length < 12000) image else "")
            } else if (m.groupValues[5].isEmpty()) {
                open += if (announced >= 0) announced else open.lastOrNull() ?: 0
                announced = -1
            } else {
                open.removeLastOrNull()
            }
        }
        return items
    }

    fun write(items: List<Favorite>): String {
        val out = StringBuilder("<!DOCTYPE NETSCAPE-Bookmark-file-1>\n" +
            "<META HTTP-EQUIV=\"Content-Type\" CONTENT=\"text/html; charset=UTF-8\">\n" +
            "<TITLE>Bookmarks</TITLE>\n<H1>Bookmarks</H1>\n")
        fun list(parent: Int) {
            out.append("<DL><p>\n")
            for (f in items.filter { it.parent == parent }) {
                if (f.folder) {
                    out.append("<DT><H3>${escape(f.title)}</H3>\n")
                    list(f.id)
                } else {
                    val image = if (f.icon.isEmpty()) "" else " ICON=\"${escape(f.icon)}\""
                    out.append("<DT><A HREF=\"${escape(f.url)}\"$image>${escape(f.title)}</A>\n")
                }
            }
            out.append("</DL><p>\n")
        }
        list(0)
        return out.toString()
    }
}
