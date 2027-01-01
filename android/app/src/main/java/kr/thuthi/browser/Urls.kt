package kr.thuthi.browser

import java.net.URI
import java.net.URLDecoder
import java.net.URLEncoder

/** What is typed into the address bar. The same rules as host/views/url_util.cpp. */
object Urls {
    /** The browser's own pages. The name cannot exist on the network. */
    const val OWN = "https://thuthi-browser.invalid/"
    const val NEW_TAB = OWN + "newtab"

    private val port = Regex(":(\\d{1,5})$")
    private val v4 = Regex("^\\d{1,3}(\\.\\d{1,3}){3}$")
    private val hierarchical = Regex("^[a-zA-Z][a-zA-Z0-9+.-]*://.*", RegexOption.DOT_MATCHES_ALL)
    private val opaque = Regex("^(about|data|blob|javascript|view-source|mailto|tel):.*",
        setOf(RegexOption.IGNORE_CASE, RegexOption.DOT_MATCHES_ALL))
    private val domain = Regex("^([\\p{L}\\p{N}_-]+\\.)+\\p{L}[\\p{L}\\p{N}-]+$")

    private class HostPort(val host: String, val hasPort: Boolean)

    private fun split(raw: String): HostPort {
        val authority = raw.takeWhile { it != '/' && it != '?' && it != '#' }
        if (authority.startsWith("[")) {
            val close = authority.indexOf(']')
            if (close < 0) return HostPort("", false)
            return HostPort(authority.substring(1, close), authority.startsWith(":", close + 1))
        }
        val m = port.find(authority)
        if (m != null && m.groupValues[1].toInt() <= 65535) {
            return HostPort(authority.dropLast(m.value.length), true)
        }
        return HostPort(authority, false)
    }

    private fun isIp(host: String): Boolean =
        if (v4.matches(host)) host.split('.').all { it.toInt() <= 255 }
        else host.count { it == ':' } >= 2 && host.all { it in "0123456789abcdefABCDEF:." }

    private fun isLocal(hp: HostPort): Boolean =
        hp.host.equals("localhost", true) || hp.host.endsWith(".localhost", true) ||
            isIp(hp.host) || (hp.hasPort && hp.host.isNotEmpty() && '.' !in hp.host)

    private fun hasScheme(text: String) = hierarchical.matches(text) || opaque.matches(text)

    fun normalize(raw: String): String {
        val text = raw.trim()
        if (text.isEmpty() || hasScheme(text)) return text
        return (if (isLocal(split(text))) "http://" else "https://") + text
    }

    fun looksLikeUrl(raw: String): Boolean {
        val text = raw.trim()
        if (text.isEmpty()) return false
        if (hasScheme(text)) return true
        if (text.any { it.isWhitespace() } || text.startsWith("/")) return false
        val hp = split(text)
        return isLocal(hp) || domain.matches(hp.host)
    }

    fun search(query: String, engine: String): String {
        val q = URLEncoder.encode(query, "UTF-8").replace("+", "%20")
        return when (engine) {
            "bing" -> "https://www.bing.com/search?q=$q"
            "naver" -> "https://search.naver.com/search.naver?query=$q"
            else -> "https://www.google.com/search?q=$q"
        }
    }

    fun resolve(raw: String, engine: String): String {
        val text = raw.trim()
        if (text.isEmpty()) return ""
        return if (looksLikeUrl(text)) normalize(text) else search(text, engine)
    }

    fun isOwn(url: String?) = url != null && url.startsWith(OWN)
    fun isWeb(url: String?) =
        url != null && (url.startsWith("https://") || url.startsWith("http://")) && !isOwn(url)

    /** "https://example.com", or nothing for what is not a website. */
    fun origin(url: String?): String {
        if (!isWeb(url)) return ""
        return try {
            // Not URI(url): plenty of real addresses are not valid for it.
            val scheme = url!!.substringBefore("://").lowercase()
            val authority = url.substringAfter("://").takeWhile { it !in "/?#\\" }
                .substringAfterLast('@')
            val uri = URI("$scheme://${authority.lowercase()}")
            val usual = if (scheme == "https") 443 else 80
            scheme + "://" + (uri.host ?: return "") +
                (if (uri.port == -1 || uri.port == usual) "" else ":${uri.port}")
        } catch (_: Exception) {
            ""
        }
    }

    /** The address of the same page for computers, when this is one for phones (m.example.com). */
    fun forComputer(url: String): String? {
        val m = Regex("^(https?://)([^/?#\\\\@]+)(.*)$", RegexOption.DOT_MATCHES_ALL).find(url) ?: return null
        val (scheme, host, rest) = m.destructured
        val parts = host.split('.')
        val at = parts.indexOfFirst { it.lowercase() == "m" || it.lowercase() == "mobile" }
        // ko.m.wikipedia.org has it in the middle. What is left has to be a name still.
        if (at !in 0..1 || parts.size - at < 3) return null
        return scheme + (parts.take(at) + parts.drop(at + 1)).joinToString(".") + rest
    }

    fun host(url: String?): String = origin(url).substringAfter("://")

    /** Whether passwords are kept: only where nobody on the way can read the page. */
    fun acceptsPasswords(origin: String): Boolean {
        if (origin.startsWith("https://")) return true
        if (!origin.startsWith("http://")) return false
        val host = origin.removePrefix("http://").substringBeforeLast(":").ifEmpty { return false }
        return host == "localhost" || host.endsWith(".localhost") ||
            (v4.matches(host) && host.startsWith("127."))
    }

    /** For the address bar while nobody edits it. */
    fun display(url: String): String {
        val shown = failed(url) ?: url
        return if (isOwn(shown) || shown == "about:blank") "" else shown.removePrefix("https://").removeSuffix("/")
    }

    /** The page that the one about a failure stands for. */
    fun failed(url: String): String? =
        if (!url.startsWith(OWN + "failed?url=")) null
        else URLDecoder.decode(url.substringAfter("?url="), "UTF-8").takeIf(::isWeb)
}
