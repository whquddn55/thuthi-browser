package kr.thuthi.browser

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.util.AtomicFile
import android.util.Base64
import com.goterl.lazysodium.LazySodiumAndroid
import com.goterl.lazysodium.SodiumAndroid
import com.sun.jna.NativeLong
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.security.SecureRandom
import java.text.Normalizer
import java.util.concurrent.Executors
import kotlin.math.abs

/**
 * Passwords the user chose to keep. The file is the one of the desktop browser
 * (host/views/vault.cpp), so either can open what the other wrote.
 *
 * All of it is encrypted with a random key, which is in the file as well,
 * encrypted with one that Argon2id makes from the password of the vault.
 * Nothing that opens the vault is stored anywhere, not in Android's keystore
 * either. While it is open every password stays encrypted until it is used.
 */
class Vault(context: Context, private val changed: () -> Unit) {
    class Login(val origin: String, val user: String, var used: Long, var sealed: ByteArray)

    private val path = File(context.filesDir, "thuthi-vault.json")
    private val sodium: SodiumAndroid by lazy { LazySodiumAndroid(SodiumAndroid()).sodium }
    private val handler = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadExecutor()

    private var file: JSONObject? = null
    private var key: ByteArray? = null
    private var lastUse = 0L
    private var verified = 0L
    var lockAfter = 15
    var busy = false
        private set
    var damaged = false
        private set
    val logins = mutableListOf<Login>()
    val never = mutableListOf<String>()

    init {
        file = read(path)
        damaged = path.exists() && file == null
    }

    private fun read(from: File): JSONObject? = try {
        parse(AtomicFile(from).readFully().decodeToString())
    } catch (_: Exception) {
        null
    }

    private fun parse(text: String): JSONObject? = try {
        JSONObject(text).takeIf {
            it.optInt("version") == 1 && it.optJSONObject("kdf") != null &&
                it.opt("key") is String && it.opt("data") is String
        }
    } catch (_: Exception) {
        null
    }

    val state: String
        get() {
            lockIfUnused()
            return if (key != null) "open" else if (file == null) "none" else "locked"
        }
    val isOpen get() = state == "open"

    /** Whether the password was given a moment ago. */
    val justVerified get() = isOpen && SystemClock.elapsedRealtime() - verified < 2 * 60_000

    private val timer = object : Runnable {
        override fun run() {
            lockIfUnused()
            if (key != null) handler.postDelayed(this, 20_000)
        }
    }

    // This clock goes on while the phone sleeps and nobody can set it back.
    private fun lockIfUnused() {
        if (key != null && lockAfter > 0 && SystemClock.elapsedRealtime() - lastUse > lockAfter * 60_000L) lock()
    }

    private fun touch() {
        lastUse = SystemClock.elapsedRealtime()
        handler.removeCallbacks(timer)
        handler.postDelayed(timer, 20_000)
    }

    // ---- encryption

    private fun random(size: Int) = ByteArray(size).also { SecureRandom().nextBytes(it) }

    /** nonce + mac + ciphertext. */
    private fun seal(key: ByteArray, plain: ByteArray, about: ByteArray): ByteArray {
        val nonce = random(NONCE)
        val cipher = ByteArray(plain.size)
        val mac = ByteArray(MAC)
        val ok = sodium.crypto_aead_xchacha20poly1305_ietf_encrypt_detached(cipher, mac, null, plain,
            plain.size.toLong(), about, about.size.toLong(), null, nonce, key)
        check(ok == 0)
        return nonce + mac + cipher
    }

    private fun open(key: ByteArray, sealed: ByteArray, about: ByteArray): ByteArray? {
        val size = sealed.size - NONCE - MAC
        if (size < 0) return null
        val plain = ByteArray(size)
        val ok = sodium.crypto_aead_xchacha20poly1305_ietf_decrypt_detached(plain, null,
            sealed.copyOfRange(NONCE + MAC, sealed.size), size.toLong(),
            sealed.copyOfRange(NONCE, NONCE + MAC), about, about.size.toLong(),
            sealed.copyOfRange(0, NONCE), key)
        return if (ok == 0) plain else null
    }

    private fun subKey(key: ByteArray, use: String): ByteArray {
        val out = ByteArray(KEY)
        val text = use.toByteArray()
        check(sodium.crypto_generichash(out, KEY, text, text.size.toLong(), key, KEY) == 0)
        return out
    }

    private inline fun <T> withKey(use: String, from: ByteArray = key!!, work: (ByteArray) -> T): T {
        val sub = subKey(from, use)
        try {
            return work(sub)
        } finally {
            sub.fill(0)
        }
    }

    private fun aboutLogin(origin: String, user: String) =
        "thuthi-browser login\n$origin\n$user".toByteArray()

    // As Qt writes it: the names in order, nothing in between.
    private fun aboutKey(kdf: JSONObject) = ("thuthi-browser vault key\n" +
        "{\"memory\":${kdf.optInt("memory")},\"name\":\"${kdf.optString("name")}\"," +
        "\"passes\":${kdf.optInt("passes")},\"salt\":\"${kdf.optString("salt")}\"}").toByteArray()

    private fun newKdf() = JSONObject().put("name", "argon2id").put("memory", 256 * 1024)
        .put("passes", 3).put("salt", to64(random(SALT)))

    private fun derive(kdf: JSONObject, password: String, then: (ByteArray?) -> Unit) {
        busy = true
        changed()
        val memory = kdf.optInt("memory")
        val passes = kdf.optInt("passes")
        val salt = from64(kdf.optString("salt"))
        val secret = Normalizer.normalize(password, Normalizer.Form.NFC).toByteArray()
        worker.execute {
            val out = ByteArray(KEY)
            val fine = memory in 8..2 * 1024 * 1024 && passes in 1..64 && salt.size == SALT && try {
                sodium.crypto_pwhash(out, KEY.toLong(), secret, secret.size.toLong(), salt,
                    passes.toLong(), NativeLong(memory * 1024L), ARGON2ID) == 0
            } catch (_: Throwable) {
                false
            }
            secret.fill(0)
            handler.post {
                busy = false
                then(if (fine) out else null)
                out.fill(0)
                changed()
            }
        }
    }

    private fun openKey(from: JSONObject, passwordKey: ByteArray): ByteArray? =
        open(passwordKey, from64(from.getString("key")), aboutKey(from.getJSONObject("kdf")))
            ?.takeIf { it.size == KEY }

    private fun sealKey(into: JSONObject, passwordKey: ByteArray, kdf: JSONObject) {
        into.put("key", to64(seal(passwordKey, key!!, aboutKey(kdf)))).put("kdf", kdf)
    }

    // ---- opening and closing

    fun create(password: String, done: (Boolean) -> Unit) {
        if (busy || file != null || weakness(password) != null) return done(false)
        val kdf = newKdf()
        derive(kdf, password) { passwordKey ->
            // Whatever is there may still be saved by someone, so it is not replaced.
            val free = !path.exists() ||
                path.renameTo(File(path.path + ".old-" + System.currentTimeMillis()))
            var ok = passwordKey != null && free
            if (ok) {
                key = random(KEY)
                file = JSONObject().put("version", 1).also { sealKey(it, passwordKey!!, kdf) }
                ok = write()
            }
            if (ok) {
                damaged = false
                verified = SystemClock.elapsedRealtime()
                touch()
            } else {
                lock()
                file = null
            }
            done(ok)
        }
    }

    fun unlock(password: String, done: (Boolean) -> Unit) {
        val from = file
        if (busy || from == null) return done(false)
        derive(from.getJSONObject("kdf"), password) { passwordKey ->
            val opened = passwordKey?.let { openKey(from, it) }
            val ok = opened != null && (key != null || readContent(from, opened))
            if (ok) {
                key?.fill(0)
                key = opened
                verified = SystemClock.elapsedRealtime()
                touch()
            }
            done(ok)
        }
    }

    // The key of the vault changes as well. With the old one, an old copy of
    // the file and the old password would open everything saved from now on.
    fun changePassword(old: String, new: String, done: (Boolean) -> Unit) {
        if (weakness(new) != null) return done(false)
        unlock(old) { ok ->
            if (!ok) return@unlock done(false)
            val kdf = newKdf()
            derive(kdf, new) { passwordKey -> done(passwordKey != null && key != null && changeKeys(passwordKey, kdf)) }
        }
    }

    private fun changeKeys(passwordKey: ByteArray, kdf: JSONObject): Boolean {
        val oldKey = key!!
        val newKey = random(KEY)
        val before = file!!
        val sealedBefore = logins.map { it.sealed }
        val again = logins.map { login ->
            val about = aboutLogin(login.origin, login.user)
            val plain = withKey(LOGINS, oldKey) { open(it, login.sealed, about) } ?: return false
            withKey(LOGINS, newKey) { seal(it, plain, about) }.also { plain.fill(0) }
        }
        logins.forEachIndexed { i, login -> login.sealed = again[i] }
        key = newKey
        file = JSONObject(before.toString()).also { sealKey(it, passwordKey, kdf) }
        if (write()) {
            oldKey.fill(0)
            return true
        }
        logins.forEachIndexed { i, login -> login.sealed = sealedBefore[i] }
        key = oldKey
        file = before
        return false
    }

    fun lock() {
        val was = key ?: return
        was.fill(0)
        key = null
        logins.clear()
        never.clear()
        verified = 0
        handler.removeCallbacks(timer)
        changed()
    }

    fun destroy() {
        if (busy) return
        lock()
        file = null
        damaged = false
        AtomicFile(path).delete()
        changed()
    }

    /** The file as it is, for keeping a copy or for the desktop browser. */
    fun exported(): String? = file?.toString()

    /** Takes over a vault from elsewhere. Only where there is none. */
    fun adopt(text: String): Boolean {
        val given = parse(text) ?: return false
        if (busy || file != null || path.exists()) return false
        file = given
        if (!store(given)) {
            file = null
            return false
        }
        changed()
        return true
    }

    // ---- content

    private fun readContent(from: JSONObject, with: ByteArray): Boolean {
        val plain = withKey(DATA, with) { open(it, from64(from.getString("data")), ABOUT_DATA) } ?: return false
        val content = JSONObject(plain.decodeToString())
        plain.fill(0)
        logins.clear()
        never.clear()
        for (o in content.optJSONArray("logins").objects()) {
            logins += Login(o.getString("origin"), o.getString("user"), o.optDouble("used", 0.0).toLong(),
                from64(o.getString("password")))
        }
        content.optJSONArray("never")?.let { for (i in 0 until it.length()) never += it.getString(i) }
        return true
    }

    private fun write(): Boolean {
        val into = file ?: return false
        if (key == null) return false
        val content = JSONObject().put("never", JSONArray(never)).put("logins", JSONArray(logins.map {
            JSONObject().put("origin", it.origin).put("user", it.user).put("used", it.used)
                .put("password", to64(it.sealed))
        }))
        val plain = content.toString().toByteArray()
        into.put("data", to64(withKey(DATA) { seal(it, plain, ABOUT_DATA) }))
        plain.fill(0)
        return store(into)
    }

    private fun store(json: JSONObject): Boolean {
        val atomic = AtomicFile(path)
        val out = try {
            atomic.startWrite()
        } catch (_: Exception) {
            return false
        }
        return try {
            out.write(json.toString().toByteArray())
            atomic.finishWrite(out)
            true
        } catch (_: Exception) {
            atomic.failWrite(out)
            false
        }
    }

    private fun find(origin: String, user: String) = logins.find { it.origin == origin && it.user == user }

    /** Last used first. */
    fun loginsFor(origin: String): List<Login> =
        if (isOpen) logins.filter { it.origin == origin }.sortedByDescending { it.used } else emptyList()

    fun password(origin: String, user: String): String? {
        if (!isOpen) return null
        val login = find(origin, user) ?: return null
        val plain = withKey(LOGINS) { open(it, login.sealed, aboutLogin(origin, user)) } ?: return null
        login.used = System.currentTimeMillis()
        touch()
        return plain.decodeToString().also { plain.fill(0) }
    }

    fun save(origin: String, user: String, password: String): Boolean {
        if (!isOpen || password.isEmpty() || !Urls.acceptsPasswords(origin)) return false
        val plain = password.toByteArray()
        val sealed = withKey(LOGINS) { seal(it, plain, aboutLogin(origin, user)) }
        plain.fill(0)
        val now = System.currentTimeMillis()
        find(origin, user)?.let { it.sealed = sealed; it.used = now } ?: logins.add(Login(origin, user, now, sealed))
        touch()
        return write().also { changed() }
    }

    fun remove(origin: String, user: String): Boolean {
        if (!isOpen || !logins.removeAll { it.origin == origin && it.user == user }) return false
        touch()
        return write().also { changed() }
    }

    fun setNever(origin: String, on: Boolean) {
        if (!isOpen) return
        never.remove(origin)
        if (on) never += origin
        write()
        changed()
    }

    companion object {
        private const val KEY = 32
        private const val NONCE = 24
        private const val MAC = 16
        private const val SALT = 16
        private const val ARGON2ID = 2
        private const val LOGINS = "login passwords"
        private const val DATA = "vault data"
        private val ABOUT_DATA = "thuthi-browser vault data".toByteArray()

        private fun to64(bytes: ByteArray) = Base64.encodeToString(bytes, Base64.NO_WRAP)
        private fun from64(text: String): ByteArray = try {
            Base64.decode(text, Base64.DEFAULT)
        } catch (_: IllegalArgumentException) {
            ByteArray(0)
        }

        /** Why a password will not do for a vault, or null. */
        fun weakness(password: String): String? {
            if (password.length < 10) return "10자 이상이어야 합니다"
            val steps = password.zipWithNext().count { (a, b) -> abs(a - b) <= 1 }
            if (password.toSet().size < 5 || steps > password.length / 2) {
                return "같은 글자나 이어지는 글자가 너무 많습니다"
            }
            return null
        }
    }
}
