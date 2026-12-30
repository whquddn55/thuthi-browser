package kr.thuthi.browser

import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.os.Handler
import android.os.Looper
import org.json.JSONObject
import java.io.BufferedReader
import java.net.Inet4Address
import java.net.Inet6Address
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.NetworkInterface
import java.net.ServerSocket
import java.net.Socket

/**
 * Linking with the computer over Tailscale (host/views/tailnet.*,
 * which says how it works). The computer looks for the phone; here somebody has
 * to answer. That is only so at the phone's Tailscale address, while the app is
 * in front and has no computer yet, or cannot reach it and the user is looking.
 */
class Nearby(private val app: MainActivity, private val link: Link) {
    private val handler = Handler(Looper.getMainLooper())
    private val network = app.getSystemService(ConnectivityManager::class.java)
    private var watching: ConnectivityManager.NetworkCallback? = null

    @Volatile private var server: ServerSocket? = null
    @Volatile private var guest: Socket? = null
    private var front = false
    private var looking = false // the user is on the page about it
    private var asking = false

    /** The phone's own address in Tailscale; empty while it is off. */
    var address = ""
        private set

    fun json(): JSONObject = JSONObject().put("address", address).put("auto", app.data.flag("linkComputer")).put("asking", asking)

    fun setFront(on: Boolean) {
        front = on
        update()
    }

    fun setLooking(on: Boolean) {
        if (looking == on) return
        looking = on
        update()
    }

    /** The computer may have forgotten the phone, and look for it again. */
    private fun free() = link.state == "none" || link.linked && !link.connected

    /** Opens or closes the door, whichever is right by now. */
    fun update() {
        watch(front)
        val now = if (front) ownAddress() else null
        val shown = now?.hostAddress.orEmpty()
        if (front && shown != address) {
            address = shown
            app.changed()
        }
        val open = now != null && free() && (looking || app.data.flag("linkComputer") && link.state == "none")
        if (open && server?.inetAddress == now) return
        close()
        if (open) listen(now!!)
    }

    /** Tailscale may be switched on or off meanwhile. */
    private fun watch(on: Boolean) {
        if (on == (watching != null)) return
        watching?.let { network.unregisterNetworkCallback(it) }
        watching = null
        if (!on) return
        val callback = object : ConnectivityManager.NetworkCallback() {
            override fun onAvailable(network: Network) = again().also { handler.postDelayed({ link.retry() }, 700) }
            override fun onLost(network: Network) = again()
            private fun again() {
                handler.removeCallbacks(soon)
                handler.postDelayed(soon, 700)
            }
        }
        network.registerNetworkCallback(NetworkRequest.Builder().removeCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN)
            .addTransportType(NetworkCapabilities.TRANSPORT_VPN).build(), callback)
        watching = callback
    }

    private val soon = Runnable { if (front) update() }

    private fun close() {
        server?.let { runCatching { it.close() } }
        server = null
        // Not one that is being linked right now: that is how it ends.
        if (!asking && free()) hangUp()
    }

    private fun hangUp() {
        guest?.let { runCatching { it.close() } }
        guest = null
    }

    private fun listen(at: InetAddress) {
        val open = try {
            ServerSocket().apply {
                reuseAddress = true
                bind(InetSocketAddress(at, PORT), 4)
            }
        } catch (_: Exception) {
            return
        }
        server = open
        Thread({
            while (!open.isClosed) {
                val socket = try { open.accept() } catch (_: Exception) { break }
                if (guest != null || !isTailscale(socket.inetAddress)) {
                    runCatching { socket.close() }
                    continue
                }
                guest = socket
                Thread({
                    try {
                        serve(socket)
                    } catch (_: Exception) {
                        // It hung up, or is something else.
                    }
                    runCatching { socket.close() }
                    handler.post { if (guest === socket) { guest = null; asking = false; dialog?.dismiss(); dialog = null; app.changed() } }
                }, "nearby").start()
            }
        }, "nearby").start()
    }

    private var dialog: android.app.Dialog? = null

    private fun serve(socket: Socket) {
        socket.soTimeout = 10_000
        val lines = socket.getInputStream().bufferedReader()
        val hi = JSONObject(line(lines) ?: return)
        if (hi.optString("app") != "thuthi-browser" || hi.optString("k") != "hi") return
        val from = socket.inetAddress
        // What Tailscale calls it, which nobody else can claim.
        val known = from.canonicalHostName.takeIf { it.endsWith(".ts.net") || it.endsWith(".ts.net.") }?.substringBefore('.')
        val name = known ?: SharedFavorites.clean(hi.optString("name")).take(60).ifBlank { "PC" }
        say(socket, JSONObject().put("k", "wait").put("v", VERSION))
        handler.post { ask(socket, name, from.hostAddress.orEmpty()) }
        // The user takes the time they need. The answer to "yes" is the key.
        socket.soTimeout = 3 * 60_000
        val answer = JSONObject(line(lines) ?: return)
        if (answer.optString("k") != "link") {
            // An older version answers with a code.
            handler.post { app.notice("PC의 thuthi-browser를 새 버전으로 바꾸세요") }
            return
        }
        val key = android.util.Base64.decode(answer.optString("secret"), android.util.Base64.DEFAULT)
        // To where the knock came from, whatever else it says.
        handler.post { if (agreed === socket && free()) link.begin(key, from.hostAddress.orEmpty(), answer.optInt("port")) }
    }

    @Volatile private var agreed: Socket? = null

    private fun ask(socket: Socket, name: String, address: String) {
        if (guest !== socket || socket.isClosed || !free() || !front) return
        asking = true
        app.changed()
        dialog = app.ask("$name 와(과) 연결할까요?",
            "같은 Tailscale에 있는 PC입니다 ($address). 연결하면 즐겨찾기와 로그인 상태를 함께 쓰고, 서로의 열린 탭을 보고, 페이지를 주고받습니다. 모두 두 기기 사이에서만 오갑니다. 비밀번호와 시크릿 탭은 보내지 않습니다.",
            "안 함", "연결", {
                asking = false
                dialog = null
                app.data.set("linkComputer", false)
                answer(socket, "no")
                handler.postDelayed({ if (guest === socket) hangUp(); update() }, 500)
                app.changed()
            }) {
            asking = false
            dialog = null
            agreed = socket
            answer(socket, "yes")
            app.changed()
        }
    }

    private fun answer(socket: Socket, what: String) = Thread { runCatching { say(socket, JSONObject().put("k", what)) } }.start()

    private fun say(socket: Socket, what: JSONObject) = socket.getOutputStream().run {
        write("$what\n".toByteArray())
        flush()
    }

    private fun line(from: BufferedReader): String? {
        val text = StringBuilder()
        while (true) {
            val c = from.read()
            if (c < 0) return null
            if (c == '\n'.code) return text.toString()
            if (text.length > 4096) return null
            text.append(c.toChar())
        }
    }

    companion object {
        private const val PORT = 47815 // tailnet.cpp
        private const val VERSION = 2

        /** 100.64.0.0/10 and fd7a:115c:a1e0::/48. */
        fun isTailscale(address: InetAddress): Boolean {
            val b = address.address
            return when (address) {
                is Inet4Address -> b[0].toInt() and 255 == 100 && b[1].toInt() and 0xc0 == 64
                is Inet6Address -> b.take(6).map { it.toInt() and 255 } == listOf(0xfd, 0x7a, 0x11, 0x5c, 0xa1, 0xe0)
                else -> false
            }
        }

        private fun ownAddress(): InetAddress? = try {
            // Mobile networks use the same range of IPv4, but not through a tunnel of an app.
            NetworkInterface.getNetworkInterfaces().asSequence().filter { it.isUp && it.name.startsWith("tun") }
                .flatMap { it.inetAddresses.asSequence() }.filter(::isTailscale).minByOrNull { it.address.size }
        } catch (_: Exception) {
            null
        }
    }
}
