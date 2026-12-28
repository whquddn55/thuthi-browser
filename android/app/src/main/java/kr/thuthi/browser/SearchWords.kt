package kr.thuthi.browser

import android.os.Handler
import android.os.Looper
import org.json.JSONArray
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLEncoder
import java.nio.charset.Charset
import java.util.concurrent.Executors

/**
 * What the search engine suggests while something is typed into the address bar.
 * It learns what is typed and nothing else: no cookies, nothing about the phone.
 * Nothing at all is asked for private tabs and for what may be an address.
 */
class SearchWords(private val app: MainActivity) {
    private val handler = Handler(Looper.getMainLooper())
    private val worker = Executors.newCachedThreadPool()
    private var typed = ""
    private var words = emptyList<String>()
    private var number = 0

    fun wanted(typed: String) =
        app.data.flag("searchSuggestions") && app.tabs.active?.private == false && mayAsk(typed)

    /** The ones known for |now|. When there are better ones |then| gets them. */
    fun of(now: String, then: (List<String>) -> Unit): List<String> {
        if (now == typed) return words
        stop()
        typed = now
        // Until the answer is there the last ones stay, if they still fit.
        words = if (wanted(now)) words.filter { it.startsWith(now, true) && !it.equals(now, true) } else emptyList()
        if (!wanted(now)) return words
        val mine = number
        val engine = app.data.text("searchEngine")
        val agent = app.pages.phoneAgent
        handler.postDelayed({
            worker.execute {
                val found = ask(address(engine, now), agent)?.let { parse(engine, it) }?.filter { !it.equals(now, true) }
                handler.post {
                    if (mine == number && found != null && found != words) {
                        words = found
                        then(found)
                    }
                }
            }
        }, DELAY)
        return words
    }

    /** What is still on its way is not wanted any more. */
    fun stop() {
        ++number
        handler.removeCallbacksAndMessages(null)
        typed = ""
    }

    fun forget() {
        stop()
        words = emptyList()
    }

    private fun ask(url: String, agent: String): String? = try {
        val connection = URL(url).openConnection() as HttpURLConnection
        connection.connectTimeout = PATIENCE
        connection.readTimeout = PATIENCE
        connection.instanceFollowRedirects = false
        // Else Android tells the model of the phone.
        connection.setRequestProperty("User-Agent", agent)
        try {
            if (connection.responseCode != 200) null else connection.inputStream.use { input ->
                val out = ByteArrayOutputStream()
                val buffer = ByteArray(8192)
                while (out.size() < MOST_BYTES) {
                    val n = input.read(buffer)
                    if (n < 0) break
                    out.write(buffer, 0, n)
                }
                String(out.toByteArray(), charset(connection.contentType))
            }
        } finally {
            connection.disconnect()
        }
    } catch (_: Exception) { // no network, or something that is no answer
        null
    }

    companion object {
        private const val DELAY = 150L
        private const val PATIENCE = 2000
        private const val MOST_BYTES = 256 * 1024
        private const val MOST = 6
        private val scheme = Regex("^[a-zA-Z][a-zA-Z0-9+.-]*:.*", RegexOption.DOT_MATCHES_ALL)

        /** Whether |typed| can only be something to search for: addresses are nobody else's business. */
        fun mayAsk(typed: String): Boolean {
            val text = typed.trim()
            if (text.isEmpty() || text.length > 100 || text.any { it in "@/\\" }) return false
            if (scheme.matches(text) || Urls.looksLikeUrl(text)) return false
            // One word with a dot is an address that is not finished yet.
            return '.' !in text || text.any { it.isWhitespace() }
        }

        fun address(engine: String, typed: String): String {
            val q = URLEncoder.encode(typed.trim(), "UTF-8").replace("+", "%20")
            return when (engine) {
                "bing" -> "https://api.bing.com/qsonhs.aspx?mkt=ko-KR&q=$q"
                "naver" -> "https://ac.search.naver.com/nx/ac?q=$q&st=100&r_format=json&r_enc=UTF-8&q_enc=UTF-8"
                else -> "https://www.google.com/complete/search?client=chrome&ie=utf-8&oe=utf-8&q=$q"
            }
        }

        /** What to search for in the answer of |engine|, best first; nothing for what is no answer. */
        fun parse(engine: String, text: String): List<String> = try {
            when (engine) {
                "naver" -> {
                    val items = JSONObject(text).getJSONArray("items").getJSONArray(0)
                    (0 until items.length()).map { items.getJSONArray(it).getString(0) }
                }
                "bing" -> JSONObject(text).getJSONObject("AS").optJSONArray("Results").objects()
                    .flatMap { it.optJSONArray("Suggests").objects() }.map { it.optString("Txt") }
                else -> {
                    val answer = JSONArray(text)
                    val items = answer.getJSONArray(1)
                    // The others are addresses, results of sums and the like.
                    val kinds = answer.getJSONObject(4).getJSONArray("google:suggesttype")
                    (0 until items.length()).filter { kinds.optString(it) == "QUERY" }.map { items.getString(it) }
                }
            }
        } catch (_: Exception) {
            emptyList<String>()
        }.map { it.trim() }.filter { it.isNotEmpty() && it.length <= 200 && !Urls.looksLikeUrl(it) }.distinct().take(MOST)

        private fun charset(type: String?): Charset = try {
            Charset.forName(type.orEmpty().substringAfter("charset=", "UTF-8").substringBefore(';').trim('"', ' '))
        } catch (_: Exception) {
            Charsets.UTF_8
        }
    }
}
