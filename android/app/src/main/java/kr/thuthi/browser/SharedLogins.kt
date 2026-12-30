package kr.thuthi.browser

import android.webkit.CookieManager
import androidx.webkit.CookieManagerCompat
import androidx.webkit.WebViewFeature
import org.json.JSONArray
import org.json.JSONObject
import java.security.MessageDigest
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.TimeZone

/**
 * The cookies that keep the user logged in, to and from the computer. The rules
 * and the format are those of host/views/logins_sync.*. Takes a while: not for
 * the main thread.
 */
object SharedLogins {
    private const val MOST = 3 shl 20
    private const val MOST_OF_SITE = 150
    private const val MOST_HOSTS = 400
    private val SECOND = setOf("co", "com", "ac", "go", "or", "ne", "net", "org", "gov", "edu", "pe", "re")
    private val NOISE = setOf("__cf_bm", "cf_clearance", "_cfuvid", "__cflb", "datadome", "ak_bmsc", "bm_sv", "bm_sz", "bm_mi", "_abck")
    private val PLAIN = setOf("JSESSIONID", "PHPSESSID", "ASP.NET_SessionId", "connect.sid")

    fun siteOf(name: String): String {
        val host = name.removePrefix(".").lowercase()
        if (host.contains(':') || Regex("[0-9.]+").matches(host)) return host
        val parts = host.split('.')
        val three = parts.size > 2 && parts.last().length == 2 && parts[parts.size - 2] in SECOND
        return parts.takeLast(if (three) 3 else 2).joinToString(".")
    }

    fun shared(site: String) = site.isNotEmpty() && !site.startsWith("google.") && site != "youtube.com"
    private fun noise(name: String) = name in NOISE || name.startsWith("incap_ses_") || name.startsWith("visid_incap_")

    /** Whether [theirs] is more of a login than [mine]; both are names of HttpOnly cookies. */
    fun better(mine: Set<String>, theirs: Set<String>) = theirs.any { it !in mine } && mine.all { it in theirs || it in PLAIN }

    private fun dates() = SimpleDateFormat("EEE, dd MMM yyyy HH:mm:ss 'GMT'", Locale.US).apply { timeZone = TimeZone.getTimeZone("GMT") }

    /** One line as WebView describes a cookie. */
    fun parse(line: String, host: String): JSONObject? {
        val parts = line.split(';')
        val name = parts[0].substringBefore('=').trim()
        if (name.isEmpty() || noise(name)) return null
        val o = JSONObject().put("n", name).put("v", parts[0].substringAfter('=', "").trim()).put("h", host).put("p", "/").put("s", false).put("o", false)
        for (part in parts.drop(1)) {
            val value = part.substringAfter('=', "").trim()
            when (part.substringBefore('=').trim().lowercase()) {
                "domain" -> if (value.isNotEmpty()) o.put("h", value)
                "path" -> o.put("p", value)
                "expires" -> runCatching { dates().parse(value) }.getOrNull()?.let { o.put("e", it.time) }
                "secure" -> o.put("s", true)
                "httponly" -> o.put("o", true)
                "samesite" -> o.put("m", value.lowercase())
                "partitioned" -> return null // holds only inside of one other site
            }
        }
        return o
    }

    /** What sets it again. */
    fun line(c: JSONObject): String = buildString {
        append(c.getString("n")).append('=').append(c.optString("v")).append("; Path=").append(c.optString("p", "/"))
        // Without a domain it stays with the one host, as it was.
        if (c.getString("h").startsWith(".")) append("; Domain=").append(c.getString("h").drop(1))
        if (c.optLong("e") > 0) append("; Expires=").append(dates().format(Date(c.getLong("e"))))
        if (c.optBoolean("s")) append("; Secure")
        if (c.optBoolean("o")) append("; HttpOnly")
        c.optString("m").takeIf { it in setOf("none", "lax", "strict") }?.let { append("; SameSite=").append(it) }
    }

    private fun url(host: String, path: String, secure: Boolean) = "${if (secure) "https" else "http"}://${host.removePrefix(".")}$path"

    /** The cookies that a page at each of [urls] gets, without doubles. */
    private fun read(urls: Collection<String>): List<JSONObject> {
        if (!WebViewFeature.isFeatureSupported(WebViewFeature.GET_COOKIE_INFO)) return emptyList()
        val found = LinkedHashMap<String, JSONObject>()
        for (url in urls) for (line in CookieManagerCompat.getCookieInfo(CookieManager.getInstance(), url)) {
            val c = parse(line, Urls.host(url).substringBefore(':')) ?: continue
            found["${c.getString("h")}\n${c.getString("p")}\n${c.getString("n")}"] = c
        }
        return found.values.toList()
    }

    private fun names(cookies: List<JSONObject>) = cookies.filter { it.optBoolean("o") }.map { it.getString("n") }.toSet()

    private fun hash(cookies: List<JSONObject>): String {
        val lines = cookies.filter { it.optBoolean("o") }.map { "${it.getString("h")}\n${it.getString("n")}\n${it.optString("v")}" }.sorted()
        return MessageDigest.getInstance("SHA-256").digest(lines.joinToString("\n").toByteArray()).take(16).joinToString("") { "%02x".format(it) }
    }

    /** Of the sites in [visited], the addresses of the history with the newest first. */
    fun gather(visited: List<String>): JSONArray {
        val pages = visited.filter { Urls.isWeb(it) && !Urls.isOwn(it) }
            .map { (if (it.startsWith("https:")) "https://" else "http://") + Urls.host(it).substringBefore(':') + "/" }.distinct().take(MOST_HOSTS)
        val chosen = sortedMapOf<String, JSONArray>()
        var size = 0
        for ((site, urls) in pages.groupBy { siteOf(Urls.host(it)) }) {
            if (!shared(site)) continue
            val cookies = read(urls)
            if (cookies.size > MOST_OF_SITE || names(cookies).isEmpty()) continue
            val all = JSONArray(cookies)
            val more = all.toString().toByteArray().size
            if (size + more > MOST) continue
            size += more
            chosen[site] = all
        }
        return JSONArray(chosen.map { (site, all) -> JSONObject().put("s", site).put("c", all) })
    }

    /** [seen] is what was offered before, {site: hash}. Returns the next one. */
    fun take(sites: JSONArray, seen: JSONObject): JSONObject {
        val next = JSONObject(seen.toString())
        val jar = CookieManager.getInstance()
        val now = System.currentTimeMillis()
        // Without it nobody can tell what would be lost here.
        if (!WebViewFeature.isFeatureSupported(WebViewFeature.GET_COOKIE_INFO)) return next
        for (o in sites.objects()) {
            val site = o.optString("s")
            val cookies = o.optJSONArray("c").objects()
            if (!shared(site) || cookies.size > MOST_OF_SITE) continue
            val hash = hash(cookies)
            if (next.optString(site) == hash) continue
            next.put(site, hash)
            val mine = read(cookies.map { url(it.getString("h"), it.optString("p", "/"), true) }.distinct())
            if (!better(names(mine), names(cookies))) continue
            for (c in cookies) {
                val end = c.optLong("e")
                if (siteOf(c.getString("h")) != site || noise(c.getString("n")) || end in 1 until now) continue
                jar.setCookie(url(c.getString("h"), c.optString("p", "/"), c.optBoolean("s")), line(c))
            }
        }
        jar.flush()
        return next
    }
}
