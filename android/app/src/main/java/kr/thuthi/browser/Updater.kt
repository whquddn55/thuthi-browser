package kr.thuthi.browser

import android.app.Activity
import android.app.PendingIntent
import android.app.job.JobInfo
import android.app.job.JobParameters
import android.app.job.JobScheduler
import android.app.job.JobService
import android.content.BroadcastReceiver
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.pm.PackageInstaller
import android.net.ConnectivityManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import org.json.JSONObject
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import java.util.Base64
import java.util.concurrent.Executors

/**
 * Keeps the app up to date, from the same signed update.json as the desktop
 * browser (host/views/updater.h).
 *
 * An update signed with the same key keeps everything: what the user allowed,
 * tabs and passwords. Android has the user allow once that this app installs
 * something. From then on, since Android 12, an app may replace itself without
 * a question. So the update also comes by itself at night, on the charger.
 *
 * One for the whole process; everything but the work runs on the main thread.
 */
class Updater private constructor(private val context: Context) {
    class Next(val version: String, val page: String, val url: String, val size: Long, val sha256: String)

    /** current, checking, found, loading, ready, installing, failed */
    var state = "current"
        private set
    var next: Next? = null
        private set
    private var percent = 0
    private var error = ""
    var changed: (() -> Unit)? = null

    private val main = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadExecutor()
    private val kept = context.getSharedPreferences("update", Context.MODE_PRIVATE)
    private val folder = File(context.cacheDir, "update")

    /** The settings screen for it was opened, and Android may have ended the app when the user agreed. */
    private var wanted: Boolean
        get() = System.currentTimeMillis() - kept.getLong("wanted", 0) in 0..10 * 60_000L
        set(value) = kept.edit().putLong("wanted", if (value) System.currentTimeMillis() else 0).apply()

    val mayInstall get() = context.packageManager.canRequestPackageInstalls()

    fun json(): JSONObject = JSONObject().put("state", state).put("next", next?.version.orEmpty()).put("page", next?.page.orEmpty())
        .put("size", next?.size ?: 0).put("percent", percent).put("error", error).put("checked", kept.getLong("checked", 0)).put("allowed", mayInstall)

    private fun set(state: String, error: String = "") {
        this.state = state
        this.error = error
        changed?.invoke()
    }

    /** The app came to the front. */
    fun arrive(automatic: Boolean) {
        schedule(automatic)
        if (wanted && mayInstall) return install()
        if (automatic && System.currentTimeMillis() - kept.getLong("checked", 0) > EVERY) look(false)
        else if (state == "found" && automatic && cheap()) fetch(false)
    }

    /** [asked]: the user waits for it, so failing is said. [paid]: it may be fetched with mobile data. */
    fun look(asked: Boolean, paid: Boolean = false, done: (Boolean) -> Unit = {}) {
        if (state in listOf("checking", "loading", "installing")) return done(false)
        set("checking")
        worker.execute {
            val found = try {
                read()
            } catch (e: Exception) {
                main.post {
                    if (asked) set("failed", "새 버전이 있는지 확인하지 못했습니다. 인터넷 연결을 확인해 주세요")
                    else set(if (complete()) "ready" else if (next != null) "found" else "current")
                    done(false)
                }
                return@execute
            }
            main.post {
                kept.edit().putLong("checked", System.currentTimeMillis()).apply()
                if (!later(found.version, BuildConfig.VERSION_NAME)) {
                    next = null
                    folder.deleteRecursively()
                    set("current")
                    return@post done(false)
                }
                next = found
                if (file(found).length() == found.size) {
                    set("ready")
                    return@post done(true)
                }
                set("found")
                if (paid || cheap()) fetch(asked, done) else done(false)
            }
        }
    }

    private fun read(): Next {
        val connection = URL(if (BuildConfig.DEBUG) kept.getString("url", null) ?: INFO else INFO).openConnection() as HttpURLConnection
        val text = try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 15_000
            connection.useCaches = false
            check(connection.responseCode == 200)
            connection.inputStream.use { it.readNBytesCompat(1 shl 20) }
        } finally {
            connection.disconnect()
        }
        val key = if (BuildConfig.DEBUG) kept.getString("key", null) ?: KEY else KEY
        return parse(text.decodeToString(), if (Build.SUPPORTED_ABIS[0] == "x86_64") "android-x64" else "android-arm64") { signature, data ->
            Crypto.sodium.crypto_sign_verify_detached(signature, data, data.size.toLong(), Base64.getDecoder().decode(key)) == 0
        }
    }

    private fun file(next: Next) = File(folder, "${next.sha256.take(16)}.apk")

    /** Not on the bill of the phone. */
    private fun cheap() = !(context.getSystemService(ConnectivityManager::class.java)?.isActiveNetworkMetered ?: true)

    private fun fetch(asked: Boolean, done: (Boolean) -> Unit = {}) {
        val next = next ?: return done(false)
        if (state !in listOf("found", "failed")) return done(false)
        percent = 0
        set("loading")
        worker.execute {
            val wrong = try {
                load(next)
            } catch (_: Exception) {
                "새 버전을 받지 못했습니다. 다시 하면 이어서 받습니다"
            }
            main.post {
                if (wrong.isEmpty()) set("ready") else if (asked) set("failed", wrong) else set("found")
                done(wrong.isEmpty())
            }
        }
    }

    private fun load(next: Next): String {
        folder.mkdirs()
        val part = File(folder, "${next.sha256.take(16)}.part")
        folder.listFiles()?.forEach { if (it != part) it.delete() }
        if (part.length() > next.size) part.delete()
        if (part.length() < next.size) {
            val connection = URL(next.url).openConnection() as HttpURLConnection
            try {
                connection.connectTimeout = 15_000
                connection.readTimeout = 60_000
                if (part.length() > 0) connection.setRequestProperty("Range", "bytes=${part.length()}-")
                val more = connection.responseCode == 206
                check(more || connection.responseCode == 200)
                connection.inputStream.use { from ->
                    java.io.FileOutputStream(part, more).use { to ->
                        val piece = ByteArray(1 shl 16)
                        var size = if (more) part.length() else 0
                        var said = -1
                        while (true) {
                            val n = from.read(piece)
                            if (n < 0) break
                            size += n
                            check(size <= next.size)
                            to.write(piece, 0, n)
                            val now = (size * 100 / next.size).toInt()
                            if (now == said) continue
                            said = now
                            main.post { percent = now; changed?.invoke() }
                        }
                    }
                }
            } finally {
                connection.disconnect()
            }
        }
        check(part.length() == next.size)
        val digest = MessageDigest.getInstance("SHA-256")
        part.inputStream().use { from ->
            val piece = ByteArray(1 shl 16)
            while (true) { val n = from.read(piece); if (n < 0) break; digest.update(piece, 0, n) }
        }
        if (digest.digest().joinToString("") { "%02x".format(it) } != next.sha256) {
            part.delete()
            return "받은 파일이 올바르지 않아 쓰지 않았습니다"
        }
        check(part.renameTo(file(next)))
        return ""
    }

    private fun complete() = next?.let { file(it).length() == it.size } == true

    /** What the user pressed. Without the permission it opens the page of the settings for it first. */
    fun install() {
        if (state in listOf("checking", "loading", "installing")) return
        if (!complete()) return look(true, true) { if (it) install() }
        if (!mayInstall) {
            wanted = true
            context.startActivity(Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:${context.packageName}"))
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
            return
        }
        wanted = false
        // An activity, for the question of Android. It also brings the browser back
        // when it is done, but only up to Android 13: later ones do not let an app
        // that was ended open anything.
        commit(PendingIntent.getActivity(context, 1, Intent(context, Answer::class.java),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_MUTABLE)) {}
    }

    /** At night. Only where Android does not ask, as nobody is there to answer. */
    private fun installQuietly(done: () -> Unit) {
        if (!complete() || !mayInstall || Build.VERSION.SDK_INT < 31) return done()
        commit(PendingIntent.getBroadcast(context, 2, Intent(context, Report::class.java),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_MUTABLE), done)
    }

    private fun commit(back: PendingIntent, done: () -> Unit) {
        val next = next ?: return done()
        set("installing")
        worker.execute {
            val installer = context.packageManager.packageInstaller
            var id = -1
            try {
                forgetSessions()
                val about = PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL)
                about.setAppPackageName(context.packageName)
                about.setSize(next.size)
                if (Build.VERSION.SDK_INT >= 31) about.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_NOT_REQUIRED)
                id = installer.createSession(about)
                installer.openSession(id).use { session ->
                    session.openWrite("thuthi-browser.apk", 0, next.size).use { to ->
                        file(next).inputStream().use { it.copyTo(to) }
                        session.fsync(to)
                    }
                    session.commit(back.intentSender)
                }
            } catch (e: Exception) {
                if (id >= 0) runCatching { installer.abandonSession(id) }
                main.post { set("failed", "설치하지 못했습니다: ${e.message}") }
            }
            main.post(done)
        }
    }

    private fun forgetSessions() {
        val installer = context.packageManager.packageInstaller
        installer.mySessions.forEach { runCatching { installer.abandonSession(it.sessionId) } }
    }

    /** What Android says about it. The next version is the one to hear of success. */
    private fun answered(intent: Intent, screen: Activity?) {
        when (val status = intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE)) {
            PackageInstaller.STATUS_PENDING_USER_ACTION -> {
                @Suppress("DEPRECATION")
                val question = intent.getParcelableExtra<Intent>(Intent.EXTRA_INTENT)
                if (screen != null && question != null) screen.startActivity(question) else forgetSessions()
                set("ready")
            }
            PackageInstaller.STATUS_SUCCESS -> {
                screen?.startActivity(Intent(screen, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
                folder.deleteRecursively()
                next = null
                set("current")
            }
            PackageInstaller.STATUS_FAILURE_ABORTED -> set("ready")
            PackageInstaller.STATUS_FAILURE_STORAGE -> set("failed", "휴대폰에 빈 공간이 모자랍니다")
            else -> set("failed", "설치하지 못했습니다: ${intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE) ?: status}")
        }
    }

    /** Once after an update. */
    fun isNew(): Boolean {
        val last = kept.getString("version", null)
        if (last != BuildConfig.VERSION_NAME) kept.edit().putString("version", BuildConfig.VERSION_NAME).apply()
        val updated = last != null && later(BuildConfig.VERSION_NAME, last)
        if (updated) worker.execute { folder.deleteRecursively() }
        return updated
    }

    /** The bar about a new version comes once for each. */
    fun tell(): Boolean {
        val version = next?.version ?: return false
        if (state != "ready" || kept.getString("told", null) == version) return false
        kept.edit().putString("told", version).apply()
        return true
    }

    /** The setting. */
    fun automatic(on: Boolean) = if (on) arrive(true) else schedule(false)

    private fun schedule(automatic: Boolean) {
        val jobs = context.getSystemService(JobScheduler::class.java) ?: return
        if (!automatic) return jobs.cancel(JOB)
        if (jobs.getPendingJob(JOB) != null) return
        jobs.schedule(JobInfo.Builder(JOB, ComponentName(context, Night::class.java))
            .setPeriodic(24 * 60 * 60_000L).setRequiredNetworkType(JobInfo.NETWORK_TYPE_UNMETERED)
            .setRequiresCharging(true).setRequiresDeviceIdle(true).build())
    }

    /** While the phone charges and nobody uses it. */
    class Night : JobService() {
        override fun onStartJob(job: JobParameters): Boolean {
            if (MainActivity.busy) return false
            val updater = of(this)
            updater.look(false) {
                if (MainActivity.busy) jobFinished(job, false)
                else updater.installQuietly { jobFinished(job, false) }
            }
            return true
        }

        override fun onStopJob(job: JobParameters) = false
    }

    /**
     * The answers come to these two, which no other app can reach: what they
     * open is in the answer, and MainActivity takes intents from anyone.
     */
    class Answer : Activity() {
        override fun onCreate(savedInstanceState: Bundle?) {
            super.onCreate(savedInstanceState)
            of(this).answered(intent, this)
            finish()
        }
    }

    class Report : BroadcastReceiver() {
        override fun onReceive(context: Context, intent: Intent) = of(context).answered(intent, null)
    }

    companion object {
        private const val INFO = "https://github.com/whquddn55/thuthi-browser/releases/latest/download/update.json"
        private const val KEY = "rCciJW5uditkPTjZxKwAcWAxPG4g+NuZxJyhS0LrcZQ=" // host/views/updater.cpp has the same
        private const val EVERY = 6 * 60 * 60_000L
        private const val JOB = 1

        private var one: Updater? = null
        fun of(context: Context) = one ?: Updater(context.applicationContext).also { one = it }

        private fun java.io.InputStream.readNBytesCompat(most: Int): ByteArray {
            val out = java.io.ByteArrayOutputStream()
            val piece = ByteArray(1 shl 14)
            while (true) {
                val n = read(piece)
                if (n < 0) return out.toByteArray()
                out.write(piece, 0, n)
                check(out.size() <= most)
            }
        }

        /** 1.10.0 is later than 1.9.2. */
        fun later(a: String, b: String): Boolean {
            val x = a.split('.').map { it.toIntOrNull() ?: 0 }
            val y = b.split('.').map { it.toIntOrNull() ?: 0 }
            for (i in 0 until maxOf(x.size, y.size)) {
                val order = (x.getOrElse(i) { 0 }).compareTo(y.getOrElse(i) { 0 })
                if (order != 0) return order > 0
            }
            return false
        }

        /** Throws when it is not signed by us or says nothing about phones. */
        fun parse(text: String, platform: String, signed: (ByteArray, ByteArray) -> Boolean): Next {
            val sealed = JSONObject(text)
            val data = sealed.getString("data")
            val signature = Base64.getDecoder().decode(sealed.getString("signature"))
            check(signature.size == 64 && signed(signature, data.encodeToByteArray())) { "not signed" }
            val info = JSONObject(data)
            val file = info.getJSONObject("files").getJSONObject(platform)
            return Next(info.getString("version"), info.getString("page"), file.getString("url"), file.getLong("size"), file.getString("sha256"))
                .also { check(it.sha256.matches(Regex("[0-9a-f]{64}")) && it.size > 0) }
        }
    }
}
