package kr.thuthi.browser

import android.os.Build
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.util.Base64
import org.json.JSONArray
import org.json.JSONObject
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.nio.ByteBuffer
import java.util.concurrent.Executors
import java.util.zip.DeflaterOutputStream
import java.util.zip.InflaterInputStream

/**
 * The browser on the user's computer (host/views/phone_link.*, which says how
 * it works). The two meet at a relay that reads nothing of what they send, so
 * they need not be in the same network. The phone listens while the app is in
 * front; the relay keeps for some hours what comes meanwhile.
 */
class Link(private val app: MainActivity) {
    private class Outgoing(val id: String, val message: JSONObject, val untilRead: Boolean, var posted: Long = 0)

    private val file = File(app.filesDir, FILE)
    private val handler = Handler(Looper.getMainLooper())
    private val sender = Executors.newSingleThreadExecutor()

    var state = "none" // none, pairing, linked
        private set(value) {
            if (field == value) return
            field = value
            handler.post { app.nearby.update() }
        }
    val linked get() = state == "linked"
    private var name = ""
    private var problem = "" // "", offline, limit
    private var secret = ByteArray(0)
    private var relay = ""
    private var pairedAt = 0L

    private var front = false
    private var generation = 0 // what an older connection still says is not for us
    @Volatile private var stream: HttpURLConnection? = null
    private var failures = 0
    private var since = ""
    private var lastSeen = ""
    private var lastHeard = 0L
    private val parts = HashMap<String, HashMap<Int, ByteArray>>()
    private val known = ArrayDeque<String>()

    private val outbox = mutableListOf<Outgoing>()
    private var posting = false
    private var postFailures = 0

    // The computer puts changes of both sides together; the phone only takes
    // over a state that was made from the one it has.
    var syncFavorites = true
        private set
    private var agreed = "" // the last state that came from there
    private var told = "" // the last one sent
    private var begun = false

    private var tabs: JSONArray? = null
    private var tailnet: JSONObject? = null // what the computer sees in Tailscale
    private var tabsSent = 0L
    private var tabsTold = ""
    private var vault = "" // an encrypted file that waits for the user

    init {
        load()
    }

    private fun load() {
        val o = try {
            JSONObject(android.util.AtomicFile(file).readFully().decodeToString())
        } catch (_: Exception) {
            return
        }
        secret = Base64.decode(o.optString("secret"), Base64.DEFAULT)
        relay = o.optString("relay")
        if (secret.size != SECRET || !Urls.isWeb(relay)) return
        state = "linked"
        name = o.optString("name")
        since = o.optString("since")
        lastSeen = since
        lastHeard = o.optLong("heard")
        syncFavorites = o.optBoolean("favorites", true)
        agreed = o.optString("agreed")
        told = o.optString("told")
        begun = o.optBoolean("begun")
        tabs = o.optJSONArray("tabs")
        tailnet = o.optJSONObject("tailnet")
        vault = o.optString("vault")
        o.optJSONArray("known")?.let { all -> for (i in 0 until all.length()) known += all.getString(i) }
        for (out in o.optJSONArray("outbox").objects()) {
            outbox += Outgoing(out.getString("id"), out.getJSONObject("message"), out.optBoolean("untilRead"), out.optLong("posted"))
        }
    }

    private fun save() {
        if (!linked) return
        val o = JSONObject().put("secret", to64(secret)).put("relay", relay).put("name", name).put("since", since)
            .put("heard", lastHeard).put("favorites", syncFavorites).put("agreed", agreed).put("told", told).put("begun", begun)
            .put("known", JSONArray(known.toList())).put("vault", vault)
            .put("outbox", JSONArray(outbox.map {
                JSONObject().put("id", it.id).put("message", it.message).put("untilRead", it.untilRead).put("posted", it.posted)
            }))
        tabs?.let { o.put("tabs", it) }
        tailnet?.let { o.put("tailnet", it) }
        app.data.write(FILE, o.toString())
    }

    /** Not the key: this goes to the panel. */
    fun json(): JSONObject = JSONObject().put("state", state).put("name", name).put("problem", problem)
        .put("favorites", syncFavorites).put("waiting", outbox.count { it.untilRead }).put("tabs", tabs ?: JSONArray())
        .put("tailnet", tailnet ?: JSONObject()).put("tabsKnown", tabs != null).put("vault", vault.isNotEmpty()).put("relay", Urls.host(relay))
        .put("late", state == "pairing" && System.currentTimeMillis() - pairedAt > 15_000)

    // ---- beginning and end

    /** What the QR code of the computer says, or what was typed. Returns what is wrong with it. */
    fun pair(code: String): String? {
        val given = parse(code) ?: return "연결 코드가 아닙니다. PC 설정의 휴대폰 연결에 나온 코드를 넣으세요"
        if (state != "none") end(true)
        secret = given.first
        relay = given.second
        state = "pairing"
        pairedAt = System.currentTimeMillis()
        listen()
        send(JSONObject().put("k", "hello").put("name", phoneName()))
        handler.postDelayed({ if (state == "pairing") app.changed() }, 15_500)
        app.changed()
        return null
    }

    private fun phoneName() = Settings.Global.getString(app.contentResolver, Settings.Global.DEVICE_NAME)?.takeIf { it.isNotBlank() } ?: Build.MODEL

    fun end(tell: Boolean) {
        if (state == "none") return
        if (tell) {
            val body = pack(Crypto.random(ID), JSONObject().put("k", "bye")).first()
            val url = topic("computer")
            sender.execute { post(url, body) }
        }
        stop()
        state = "none"
        secret.fill(0)
        outbox.clear()
        known.clear()
        since = ""; lastSeen = ""; name = ""; problem = ""; agreed = ""; told = ""; vault = ""; tabsTold = ""
        begun = false
        syncFavorites = true
        tabs = null
        tailnet = null
        failures = 0
        postFailures = 0
        app.data.erase(FILE)
        app.changed()
    }

    /** The app is in front, or no longer. */
    fun setFront(on: Boolean) {
        if (front == on) return
        front = on
        if (state == "none") return
        if (!on) {
            tellTabs()
            stop()
            return
        }
        failures = 0
        listen()
        // The relay has forgotten by now what it kept when the two last met.
        if (linked && syncFavorites && begun && System.currentTimeMillis() - lastHeard > 10 * HOUR) {
            send(JSONObject().put("k", "check").put("now", hash(mine())))
        }
        postNext()
    }

    // ---- encryption

    private fun key(use: String) = Crypto.hash(use.toByteArray(), Crypto.KEY, secret)
    private fun topic(to: String) = "$relay/thb" + Crypto.hash("topic to $to".toByteArray(), 16, secret).hex()

    /** One message as the texts that the relay takes. */
    private fun pack(id: ByteArray, message: JSONObject): List<String> {
        val plain = message.put("at", System.currentTimeMillis()).toString().toByteArray()
        val zipped = ByteArrayOutputStream().also { out -> DeflaterOutputStream(out).use { it.write(plain) } }.toByteArray()
        val whole = ByteBuffer.allocate(4 + zipped.size).putInt(plain.size).put(zipped).array()
        val count = (whole.size + PART - 1) / PART
        if (count > PARTS) return emptyList()
        val key = key("key to computer")
        return (0 until count).map { i ->
            val part = whole.copyOfRange(i * PART, minOf(whole.size, (i + 1) * PART))
            to64(Crypto.seal(key, id + byteArrayOf(i.toByte(), count.toByte()) + part, ABOUT))
        }
    }

    // ---- listening

    private fun stop() {
        ++generation
        parts.clear() // they come again: |since| is still in front of them
        val open = stream
        stream = null
        if (open != null) Thread { open.disconnect() }.start()
    }

    private fun listen() {
        stop()
        if (state == "none" || !front) return
        val mine = generation
        val url = topic("phone") + "/json?since=" + since.ifEmpty { "all" }
        Thread({
            var status = 0
            try {
                val connection = URL(url).openConnection() as HttpURLConnection
                connection.instanceFollowRedirects = false
                connection.connectTimeout = 15_000
                // The relay says that it is still there every 45 seconds.
                connection.readTimeout = 130_000
                stream = connection
                status = connection.responseCode
                if (status == 200) connection.inputStream.bufferedReader().useLines { lines ->
                    for (line in lines) {
                        if (generation != mine) break
                        handler.post { if (generation == mine) heard(line) }
                    }
                }
            } catch (_: Exception) {
                status = if (status == 429) 429 else 0
            }
            handler.post { if (generation == mine) again(status) }
        }, "link").start()
    }

    private fun again(status: Int) {
        val fine = status == 200
        if (!fine) {
            ++failures
            trouble(if (status == 429) "limit" else "offline")
        }
        val mine = generation
        handler.postDelayed({ if (generation == mine) listen() }, if (fine) 1000 else wait(failures, status))
    }

    private fun wait(times: Int, status: Int) = (2000L shl minOf(times, 8)).coerceAtMost(if (status == 429) 300_000 else 60_000)

    private fun trouble(what: String) {
        if (problem == what) return
        problem = what
        app.changed()
    }

    private fun heard(line: String) {
        val event = try { JSONObject(line) } catch (_: Exception) { return }
        when (event.optString("event")) {
            "open" -> {
                failures = 0
                if (postFailures == 0) trouble("") else postNext()
            }
            "message" -> {
                lastSeen = event.optString("id")
                try {
                    receive(Base64.decode(event.optString("message"), Base64.DEFAULT))
                } catch (_: Exception) {
                    // Anybody may write to the relay.
                }
                if (state == "none") return
                if (parts.isEmpty()) since = lastSeen
                save()
            }
        }
    }

    private fun receive(body: ByteArray) {
        val plain = Crypto.open(key("key to phone"), body, ABOUT) ?: return
        if (plain.size < ID + 2) return
        val id = plain.copyOf(ID).hex()
        val at = plain[ID].toInt() and 255
        val count = plain[ID + 1].toInt() and 255
        if (id in known || at >= count || count > PARTS) return
        val have = parts.getOrPut(id) { HashMap() }
        have[at] = plain.copyOfRange(ID + 2, plain.size)
        if (have.size < count) return
        parts.remove(id)
        known += id
        while (known.size > 400) known.removeFirst()
        val whole = ByteArrayOutputStream().also { out -> for (i in 0 until count) out.write(have[i]!!) }.toByteArray()
        val size = ByteBuffer.wrap(whole).int
        if (size !in 1..MOST) return
        val text = ByteArray(size)
        InflaterInputStream(ByteArrayInputStream(whole, 4, whole.size - 4)).use { zip ->
            var got = 0
            while (got < size) {
                val n = zip.read(text, got, size - got)
                if (n < 0) return
                got += n
            }
        }
        val message = JSONObject(text.decodeToString())
        // The relay could keep a message and hand it on again some day.
        if (System.currentTimeMillis() - message.optLong("at") > 24 * HOUR) return
        lastHeard = System.currentTimeMillis()
        handle(message, id)
    }

    private fun handle(message: JSONObject, id: String) {
        val kind = message.optString("k")
        if (kind == "hello") {
            val new = state == "pairing"
            state = "linked"
            name = SharedFavorites.clean(message.optString("name")).take(60).ifBlank { "PC" }
            syncFavorites = message.optBoolean("favorites", true)
            if (new) {
                app.notice("$name 와(과) 연결했습니다")
                sync()
                sendTabs()
                askForTabs()
            }
            app.changed()
            return
        }
        if (!linked) return
        when (kind) {
            "bye" -> {
                app.notice("$name 에서 연결을 끊었습니다")
                end(false)
                app.data.set("linkComputer", false) // or it would be back in a moment
            }
            "ack" -> outbox.removeAll { it.id == message.optString("of") }
            "page" -> {
                acknowledge(id)
                val url = message.optString("url")
                if (Urls.isWeb(url)) app.openFromComputer(url, message.optString("title"))
            }
            "vault" -> {
                acknowledge(id)
                vault = message.optString("file")
                app.notice("$name 에서 비밀번호 금고를 보냈습니다", "가져오기") { takeVault() }
            }
            "askTabs" -> sendTabs()
            "tabs" -> {
                tabs = JSONArray(message.optJSONArray("tabs").objects().filter { Urls.isWeb(it.optString("u")) }.take(200).map {
                    JSONObject().put("title", it.optString("t").ifBlank { it.optString("u") }).put("url", it.optString("u"))
                })
                tailnet = message.optJSONObject("tailnet")
            }
            "sync" -> {
                syncFavorites = message.optBoolean("favorites")
                if (syncFavorites) sync(true)
            }
            "askFavorites" -> sync(true)
            "favorites" -> takeFavorites(message)
        }
        app.changed()
    }

    private fun acknowledge(id: String) = send(JSONObject().put("k", "ack").put("of", id))

    // ---- sending

    private fun send(message: JSONObject, untilRead: Boolean = false) {
        outbox += Outgoing(Crypto.random(ID).hex(), message, untilRead)
        save()
        postNext()
    }

    private fun postNext() {
        if (posting || state == "none") return
        val now = System.currentTimeMillis()
        val out = outbox.find { it.posted == 0L || now - it.posted > 11 * HOUR } ?: return
        val bodies = pack(out.id.unhex(), JSONObject(out.message.toString()))
        if (bodies.isEmpty()) { // too much for the relay
            outbox -= out
            return postNext()
        }
        posting = true
        val url = topic("computer")
        val with = secret
        sender.execute {
            var status = 200
            for (body in bodies) if (status == 200) status = post(url, body)
            handler.post {
                posting = false
                if (secret !== with) return@post postNext() // that link is over
                if (status == 200) {
                    postFailures = 0
                    if (failures == 0) trouble("")
                    out.posted = System.currentTimeMillis()
                    if (!out.untilRead) outbox -= out
                    save()
                    postNext()
                } else {
                    ++postFailures
                    trouble(if (status == 429) "limit" else "offline")
                    handler.postDelayed({ if (front) postNext() }, wait(postFailures, status))
                }
            }
        }
    }

    private fun post(url: String, body: String): Int = try {
        val connection = URL(url).openConnection() as HttpURLConnection
        connection.instanceFollowRedirects = false
        connection.connectTimeout = 15_000
        connection.readTimeout = 15_000
        connection.doOutput = true
        connection.setRequestProperty("Content-Type", "text/plain")
        connection.setRequestProperty("Firebase", "no") // not on to Google's servers
        connection.outputStream.use { it.write(body.toByteArray()) }
        val status = connection.responseCode
        (if (status == 200) connection.inputStream else connection.errorStream)?.use { it.readBytes() }
        status
    } catch (_: Exception) {
        0
    }

    fun sendPage(url: String, title: String): Boolean {
        if (!linked || !Urls.isWeb(url)) return false
        send(JSONObject().put("k", "page").put("url", url).put("title", title.take(300)), true)
        app.changed()
        return true
    }

    fun askForTabs() {
        if (linked) send(JSONObject().put("k", "askTabs"))
    }

    private fun openTabs() = JSONArray(app.tabs.all.filter { !it.private && !it.agent && Urls.isWeb(it.url) && !Urls.isOwn(it.url) }.take(200).map {
        JSONObject().put("t", it.title).put("u", it.url)
    })

    private fun sendTabs() {
        val now = openTabs()
        tabsTold = now.toString()
        tabsSent = System.currentTimeMillis()
        send(JSONObject().put("k", "tabs").put("tabs", now))
    }

    /** So that the computer can show them while the app is away. */
    private fun tellTabs() {
        if (linked && System.currentTimeMillis() - tabsSent > 5 * 60_000 && openTabs().toString() != tabsTold) sendTabs()
    }

    // ---- the vault: an encrypted file, taken over only by the user

    fun takeVault() = app.replaceVault(vault) { vault = ""; save(); app.changed() }

    fun dropVault() {
        vault = ""
        save()
    }

    // ---- favorites

    private fun mine() = SharedFavorites.of(app.data.favorites)
    private fun hash(items: List<SharedFavorite>) = Crypto.hash(SharedFavorites.text(items).toByteArray(), 16).hex()

    private val syncSoon = Runnable { sync() }

    /** The user data was saved. */
    fun dataSaved() {
        if (!linked || !syncFavorites) return
        handler.removeCallbacks(syncSoon)
        handler.postDelayed(syncSoon, 2500)
    }

    fun setSyncFavorites(on: Boolean) {
        if (!linked || on == syncFavorites) return
        syncFavorites = on
        send(JSONObject().put("k", "sync").put("favorites", on))
        if (on) sync(true)
    }

    private fun sync(again: Boolean = false) {
        if (!linked || !syncFavorites) return
        val items = mine()
        val now = hash(items)
        if (!again && begun && (now == told || now == agreed)) return
        // What this was made from, the newest first.
        val from = JSONArray(listOf(told, agreed).filter { it.isNotEmpty() }.distinct())
        begun = true
        told = now
        outbox.removeAll { it.message.optString("k") == "favorites" && it.posted == 0L }
        send(JSONObject().put("k", "favorites").put("from", from).put("items", SharedFavorites.toWire(items)))
    }

    private fun takeFavorites(message: JSONObject) {
        if (!syncFavorites) return
        val from = message.optJSONArray("from") ?: return
        val now = hash(mine())
        if ((0 until from.length()).none { from.optString(it) == now }) {
            // Something changed here meanwhile. The computer puts it together.
            val theirs = hash(SharedFavorites.fromWire(message.getJSONArray("items")))
            if (theirs == now) { agreed = now; told = now } else sync(true)
            return
        }
        val items = SharedFavorites.fromWire(message.getJSONArray("items"))
        agreed = hash(items)
        if (agreed != now) app.data.replaceFavorites(SharedFavorites.adopt(items, app.data.favorites))
        told = hash(mine())
    }

    companion object {
        const val FILE = "thuthi-link.json"
        private const val DEFAULT_RELAY = "https://ntfy.sh"
        private const val SECRET = 16
        private const val ID = 8
        private const val PART = 2990 // what fits into 4096 characters of the relay
        private const val PARTS = 120
        private const val MOST = 4 shl 20
        private const val HOUR = 3_600_000L
        private const val ALPHABET = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567"
        private val ABOUT = "thuthi-browser link 1".toByteArray()

        private fun to64(bytes: ByteArray) = Base64.encodeToString(bytes, Base64.NO_WRAP)
        private fun ByteArray.hex() = joinToString("") { "%02x".format(it) }
        private fun String.unhex() = chunked(2).map { it.toInt(16).toByte() }.toByteArray()

        /** The bytes of a code and where to meet; null if a letter is wrong or missing. */
        fun parse(code: String, check: (ByteArray) -> Byte = { Crypto.hash(it, 1)[0] }): Pair<ByteArray, String>? {
            val words = code.trim().split(Regex("\\s+(?=[a-zA-Z]+://)"), 2)
            val letters = words[0].uppercase().filter { it.isLetterOrDigit() }
            if (!letters.startsWith("THB1")) return null
            val text = letters.drop(4).replace('0', 'O').replace('1', 'I').replace('8', 'B')
            if (text.length != 28 || text.any { it !in ALPHABET }) return null
            var held = 0
            var bits = 0
            val bytes = mutableListOf<Byte>()
            for (c in text) {
                held = (held shl 5 or ALPHABET.indexOf(c)) and 0xffff
                bits += 5
                if (bits >= 8) {
                    bits -= 8
                    bytes += (held shr bits).toByte()
                }
            }
            val secret = bytes.take(SECRET).toByteArray()
            if (bytes.size != SECRET + 1 || bytes[SECRET] != check(secret)) return null
            val relay = words.getOrNull(1)?.trim()?.trimEnd('/')
                // A keyboard may write all of it in capitals.
                ?.replace(Regex("^[a-zA-Z]+://[^/]*")) { it.value.lowercase() } ?: DEFAULT_RELAY
            return if (Urls.isWeb(relay)) secret to relay else null
        }
    }
}
