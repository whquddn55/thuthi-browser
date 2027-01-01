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
import java.net.InetSocketAddress
import java.net.Socket
import java.nio.ByteBuffer
import java.util.concurrent.Executors
import java.util.zip.DeflaterOutputStream
import java.util.zip.InflaterInputStream

/**
 * The browser on the user's computer (host/views/phone_link.*, which says how
 * it works). While the app is in front it stays connected to the computer's
 * Tailscale address, and to nothing else. Nearby.kt is how the two get to know
 * each other.
 */
class Link(private val app: MainActivity) {
    private class Outgoing(val id: String, val message: JSONObject)

    private val file = File(app.filesDir, FILE)
    private val handler = Handler(Looper.getMainLooper())
    private val sender = Executors.newSingleThreadExecutor()

    var state = "none" // none, linking, linked
        private set(value) {
            if (field == value) return
            field = value
            handler.post { app.nearby.update() }
        }
    val linked get() = state == "linked"
    private var name = ""
    private var secret = ByteArray(0)
    private var address = ""
    private var port = 0

    private var front = false
    private var generation = 0 // what an older connection still says is not for us
    private var trying = false
    private var socket: Socket? = null
    private var failures = 0
    private val known = ArrayDeque<String>()
    private val outbox = mutableListOf<Outgoing>() // until the computer has it

    /** The computer has answered. */
    var connected = false
        private set(value) {
            if (field == value) return
            field = value
            handler.post { app.nearby.update() }
            app.changed()
        }

    // The computer puts changes of both sides together; the phone only takes
    // over a state that was made from the one it has.
    var syncFavorites = true
        private set
    // Off for a computer that was linked when nobody was told about it.
    var syncLogins = false
        private set
    @Volatile private var loginsSeen = JSONObject() // what the computer offered, {site: hash}
    private var loginsId = ""
    private var loginsSent = ""
    private var loginsTold = "" // what it has
    private val jar = Executors.newSingleThreadExecutor()

    private var agreed = "" // the last state that came from there
    private var told = "" // the last one sent
    private var begun = false

    private var tabs: JSONArray? = null
    private var tailnet: JSONObject? = null // what the computer sees in Tailscale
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
        address = o.optString("address")
        port = o.optInt("port")
        if (o.optInt("version") != 2 || secret.size != SECRET || address.isEmpty()) {
            app.data.erase(FILE) // from when the two met at a server on the internet
            return
        }
        state = "linked"
        name = o.optString("name")
        syncFavorites = o.optBoolean("favorites", true)
        syncLogins = o.optBoolean("logins")
        loginsSeen = o.optJSONObject("loginsSeen") ?: JSONObject()
        agreed = o.optString("agreed")
        told = o.optString("told")
        begun = o.optBoolean("begun")
        tabs = o.optJSONArray("tabs")
        tailnet = o.optJSONObject("tailnet")
        vault = o.optString("vault")
        o.optJSONArray("known")?.let { all -> for (i in 0 until all.length()) known += all.getString(i) }
        for (out in o.optJSONArray("outbox").objects()) {
            outbox += Outgoing(out.getString("id"), out.getJSONObject("message"))
        }
    }

    private fun save() {
        if (!linked) return
        val o = JSONObject().put("version", 2).put("secret", to64(secret)).put("address", address).put("port", port).put("name", name)
            .put("favorites", syncFavorites).put("logins", syncLogins).put("loginsSeen", loginsSeen).put("agreed", agreed).put("told", told).put("begun", begun)
            .put("known", JSONArray(known.toList())).put("vault", vault)
            .put("outbox", JSONArray(outbox.map { JSONObject().put("id", it.id).put("message", it.message) }))
        tabs?.let { o.put("tabs", it) }
        tailnet?.let { o.put("tailnet", it) }
        app.data.write(FILE, o.toString())
    }

    /** Not the key: this goes to the panel. */
    fun json(): JSONObject = JSONObject().put("state", state).put("name", name).put("connected", connected)
        .put("favorites", syncFavorites).put("logins", syncLogins).put("waiting", outbox.count { it.message.optString("k") == "page" }).put("tabs", tabs ?: JSONArray())
        .put("tailnet", tailnet ?: JSONObject()).put("tabsKnown", tabs != null).put("vault", vault.isNotEmpty())

    // ---- beginning and end

    /** The user said yes to the computer at |address|, and it answered with a key. */
    fun begin(key: ByteArray, address: String, port: Int) {
        if (key.size != SECRET || port !in 1..65535) return
        end(true)
        secret = key
        this.address = address
        this.port = port
        state = "linking"
        connect()
        val mine = secret
        handler.postDelayed({
            if (state == "linking" && secret === mine) {
                end(false)
                app.notice("PC에 연결하지 못했습니다. PC의 방화벽이 막고 있을 수 있습니다")
            }
        }, 30_000)
        app.changed()
    }

    private fun phoneName() = Settings.Global.getString(app.contentResolver, Settings.Global.DEVICE_NAME)?.takeIf { it.isNotBlank() } ?: Build.MODEL

    fun end(tell: Boolean) {
        if (state == "none") return
        if (tell && connected) send(JSONObject().put("k", "bye"))
        stop()
        state = "none"
        secret.fill(0)
        outbox.clear()
        known.clear()
        address = ""; name = ""; agreed = ""; told = ""; vault = ""; tabsTold = ""
        begun = false
        syncFavorites = true
        syncLogins = false
        loginsSeen = JSONObject()
        loginsId = ""; loginsSent = ""; loginsTold = ""
        tabs = null
        tailnet = null
        app.data.erase(FILE)
        app.changed()
    }

    /** The app is in front, or no longer. */
    fun setFront(on: Boolean) {
        if (front == on) return
        front = on
        if (on) retry() else {
            if (connected && openTabs().toString() != tabsTold) sendTabs() // to be seen there while the app is away
            // The user may have logged in somewhere.
            if (connected && syncLogins) sendLogins { if (!front) stop() } else stop()
        }
    }

    /** Now, and not when it would be time again. */
    fun retry() {
        failures = 0
        if (!connected) connect()
    }

    // ---- encryption

    private fun key(use: String) = Crypto.hash(use.toByteArray(), Crypto.KEY, secret)

    private fun pack(out: Outgoing): ByteArray? {
        val plain = JSONObject(out.message.toString()).put("at", System.currentTimeMillis()).toString().toByteArray()
        if (plain.size > MOST) return null
        val zipped = ByteArrayOutputStream().also { to -> DeflaterOutputStream(to).use { it.write(plain) } }.toByteArray()
        val whole = ByteBuffer.allocate(ID + 4 + zipped.size).put(out.id.unhex()).putInt(plain.size).put(zipped).array()
        return (to64(Crypto.seal(key("key to computer"), whole, ABOUT)) + "\n").toByteArray()
    }

    // ---- the connection

    private fun stop() {
        ++generation
        trying = false
        handler.removeCallbacks(ask)
        val open = socket
        socket = null
        connected = false
        // After what is still to be written.
        if (open != null) sender.execute { runCatching { open.close() } }
    }

    private fun connect() {
        if (trying) return
        stop()
        if (state == "none" || !front) return
        trying = true
        val mine = generation
        val to = address
        val at = port
        Thread({
            val socket = Socket()
            try {
                socket.connect(InetSocketAddress(to, at), 8000)
                // It answers when asked, every 30 seconds.
                socket.soTimeout = 75_000
                handler.post { if (generation == mine) reached(socket) else Thread { runCatching { socket.close() } }.start() }
                val input = socket.getInputStream().buffered()
                val line = ByteArrayOutputStream()
                while (true) {
                    val c = input.read()
                    if (c < 0) break
                    if (c != '\n'.code) {
                        if (line.size() > LONGEST) break
                        line.write(c)
                        continue
                    }
                    if (line.size() > 0) {
                        val text = line.toString("ISO-8859-1")
                        line.reset()
                        handler.post { if (generation == mine) heard(text) }
                    }
                }
            } catch (_: Exception) {
                // It is off, or away.
            }
            runCatching { socket.close() }
            handler.post { if (generation == mine) again() }
        }, "link").start()
    }

    private fun reached(to: Socket) {
        socket = to
        send(JSONObject().put("k", "hello").put("name", phoneName()).put("logins", true))
        handler.postDelayed(ask, ASK)
    }

    private fun again() {
        stop()
        val mine = generation
        handler.postDelayed({ if (generation == mine) connect() }, (1000L shl minOf(failures++, 6)).coerceAtMost(60_000))
    }

    private val ask = object : Runnable {
        override fun run() {
            write("\n".toByteArray())
            handler.postDelayed(this, ASK)
        }
    }

    private fun write(line: ByteArray) {
        val to = socket ?: return
        sender.execute {
            try {
                to.getOutputStream().write(line)
            } catch (_: Exception) {
                runCatching { to.close() } // the reader notices
            }
        }
    }

    private fun heard(line: String) {
        try {
            receive(Base64.decode(line, Base64.DEFAULT))
        } catch (_: Exception) {
            return
        }
        save()
    }

    private fun receive(body: ByteArray) {
        val plain = Crypto.open(key("key to phone"), body, ABOUT) ?: return
        if (plain.size < ID + 4) return
        val id = plain.copyOf(ID).hex()
        val size = ByteBuffer.wrap(plain, ID, 4).int
        if (size !in 1..MOST) return
        val text = ByteArray(size)
        InflaterInputStream(ByteArrayInputStream(plain, ID + 4, plain.size - ID - 4)).use { zip ->
            var got = 0
            while (got < size) {
                val n = zip.read(text, got, size - got)
                if (n < 0) return
                got += n
            }
        }
        val message = JSONObject(text.decodeToString())
        val new = id !in known
        if (new) {
            known += id
            while (known.size > 400) known.removeFirst()
            handle(message)
        }
        // It keeps these until it knows that they are here.
        if (linked && message.optString("k") in KEPT && !(message.optString("k") == "logins" && !takesLogins)) send(JSONObject().put("k", "ack").put("of", id))
    }

    private fun handle(message: JSONObject) {
        val kind = message.optString("k")
        if (kind == "hello") {
            val new = state == "linking"
            state = "linked"
            failures = 0
            connected = true
            name = SharedFavorites.clean(message.optString("name")).take(60).ifBlank { "PC" }
            if (new) app.notice("$name 와(과) 연결했습니다")
            // What changed there meanwhile comes as a message of its own.
            if (new) syncFavorites = message.optBoolean("favorites", true)
            if (new) syncLogins = message.optBoolean("logins")
            for (out in outbox) pack(out)?.let(::write)
            sync()
            sendTabs()
            askForTabs()
            sendLogins()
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
            "ack" -> {
                if (message.optString("of") == loginsId) loginsTold = loginsSent
                outbox.removeAll { it.id == message.optString("of") }
            }
            "page" -> {
                val url = message.optString("url")
                if (Urls.isWeb(url)) app.openFromComputer(url, message.optString("title"))
            }
            "vault" -> {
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
                if (message.has("logins")) {
                    syncLogins = message.optBoolean("logins")
                    sendLogins()
                }
            }
            "logins" -> takeLogins(message.optJSONArray("sites") ?: JSONArray())
            "favorites" -> takeFavorites(message)
        }
        app.changed()
    }

    // ---- sending

    /** Now or never. */
    private fun send(message: JSONObject) {
        pack(Outgoing(Crypto.random(ID).hex(), message))?.let(::write)
    }

    /** Until the computer has it, however long that takes. */
    private fun keep(message: JSONObject) {
        val out = Outgoing(Crypto.random(ID).hex(), message)
        outbox += out
        save()
        if (connected) pack(out)?.let(::write)
    }

    fun sendPage(url: String, title: String): Boolean {
        if (!linked || !Urls.isWeb(url)) return false
        keep(JSONObject().put("k", "page").put("url", url).put("title", title.take(300)))
        app.changed()
        return true
    }

    fun askForTabs() {
        if (connected) send(JSONObject().put("k", "askTabs"))
    }

    private fun openTabs() = JSONArray(app.tabs.all.filter { !it.private && !it.agent && Urls.isWeb(it.url) && !Urls.isOwn(it.url) }.take(200).map {
        JSONObject().put("t", it.title).put("u", it.url)
    })

    private fun sendTabs() {
        val now = openTabs()
        tabsTold = now.toString()
        send(JSONObject().put("k", "tabs").put("tabs", now))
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
        sendSwitches()
        if (on) sync(true)
    }

    private fun sendSwitches() {
        outbox.removeAll { it.message.optString("k") == "sync" }
        keep(JSONObject().put("k", "sync").put("favorites", syncFavorites).put("logins", syncLogins))
    }

    // ---- logins

    // Not while a program may drive the pages here.
    private val takesLogins get() = syncLogins && !app.data.flag("remote")

    fun setSyncLogins(on: Boolean) {
        if (!linked || on == syncLogins) return
        syncLogins = on
        sendSwitches()
        if (on) {
            sendLogins()
            askForTabs() // it sends its own along
        }
    }

    private fun sendLogins(then: () -> Unit = {}) {
        if (!connected || !takesLogins) return then()
        val visited = app.data.history.map { it.url }
        val key = secret
        jar.execute {
            val sites = runCatching { SharedLogins.gather(visited) }.getOrDefault(JSONArray())
            handler.post {
                val text = sites.toString()
                if (connected && takesLogins && secret === key && sites.length() > 0) {
                    val now = Crypto.hash(text.toByteArray(), 16).hex()
                    if (now != loginsTold) {
                        loginsId = Crypto.random(ID).hex()
                        loginsSent = now
                        pack(Outgoing(loginsId, JSONObject().put("k", "logins").put("sites", sites)))?.let(::write)
                    }
                }
                then()
            }
        }
    }

    private fun takeLogins(sites: JSONArray) {
        if (!takesLogins) return
        val key = secret
        jar.execute {
            val next = runCatching { SharedLogins.take(sites, loginsSeen) }.getOrNull() ?: return@execute
            handler.post {
                if (!linked || secret !== key) return@post
                loginsSeen = next
                save()
            }
        }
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
        outbox.removeAll { it.message.optString("k") == "favorites" }
        keep(JSONObject().put("k", "favorites").put("from", from).put("items", SharedFavorites.toWire(items)))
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
        if (agreed != now) {
            app.data.replaceFavorites(SharedFavorites.adopt(items, app.data.favorites))
            app.startChanged()
        }
        told = hash(mine())
    }

    companion object {
        const val FILE = "thuthi-link.json"
        private const val SECRET = 16
        private const val ID = 8
        private const val MOST = 4 shl 20
        private const val LONGEST = 6 shl 20
        private const val ASK = 30_000L
        private val KEPT = setOf("page", "vault", "favorites", "sync", "logins")
        private val ABOUT = "thuthi-browser link 2".toByteArray()

        private fun to64(bytes: ByteArray) = Base64.encodeToString(bytes, Base64.NO_WRAP)
        private fun ByteArray.hex() = joinToString("") { "%02x".format(it) }
        private fun String.unhex() = chunked(2).map { it.toInt(16).toByte() }.toByteArray()
    }
}
