package kr.thuthi.browser

import android.app.DownloadManager
import android.content.ContentValues
import android.content.Intent
import android.net.Uri
import android.os.Environment
import android.provider.MediaStore
import android.util.Base64
import android.webkit.MimeTypeMap
import android.webkit.URLUtil
import org.json.JSONArray
import org.json.JSONObject
import java.io.OutputStream
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLDecoder
import java.util.concurrent.Executors

/** Files from pages, into the phone's Downloads folder or where the user says. */
class Downloads(private val app: MainActivity) {
    /** |system|: the id in the phone's DownloadManager, or -1 for one of our own. */
    class Item(val id: Int, var name: String, val type: String, var system: Long, var uri: String, var state: String, val time: Long) {
        var got = 0L
        var size = 0L
        @Volatile var cancelled = false
    }

    /** One that ends with the app; the phone goes on with the others. */
    val busy get() = items.any { it.state == "running" && it.system < 0 }

    private val manager = app.getSystemService(DownloadManager::class.java)
    private val worker = Executors.newCachedThreadPool()
    val items = mutableListOf<Item>()

    init {
        val saved = try {
            JSONArray(app.filesDir.resolve("thuthi-downloads.json").readText())
        } catch (_: Exception) {
            JSONArray()
        }
        for (o in saved.objects()) {
            val state = o.optString("state")
            items += Item(o.getInt("id"), o.optString("name"), o.optString("type"), o.optLong("system", -1), o.optString("uri"),
                if (state == "running" && o.optLong("system", -1) < 0) "failed" else state, o.optLong("time"))
        }
    }

    private fun save() = app.data.write("thuthi-downloads.json", JSONArray(items.map {
        JSONObject().put("id", it.id).put("name", it.name).put("type", it.type).put("system", it.system)
            .put("uri", it.uri).put("state", it.state).put("time", it.time)
    }).toString())

    private fun add(name: String, type: String): Item {
        val item = Item((items.maxOfOrNull { it.id } ?: 0) + 1, name, type, -1, "", "running", System.currentTimeMillis())
        items.add(0, item)
        while (items.size > 200) items.removeAt(items.size - 1)
        return item
    }

    fun start(tab: Tab, url: String, agent: String?, disposition: String?, type: String?) {
        when {
            url.startsWith("blob:") -> {
                // Any frame of that origin could read it, but one is enough.
                val from = tab.file?.takeIf { it.url == url }?.from ?: tab.main?.takeIf { blobOrigin(url) == Urls.origin(tab.web?.url) }
                (if (from != null) listOf(from) else tab.frames.toList()).forEach { app.pages.send(it, "download", url, blobOrigin(url)) }
            }
            url.startsWith("data:") -> data(url, tab.file?.takeIf { url.startsWith(it.url) }?.name.orEmpty())
            Urls.isWeb(url) -> {
                val name = fileName(url, disposition, type)
                val cookie = app.pages.cookies(tab).getCookie(url).orEmpty()
                val referrer = Urls.origin(tab.url)
                if (app.data.flag("askDownload")) {
                    app.chooseWhere(name, kind(type, name)) { fetch(url, agent.orEmpty(), cookie, referrer, name, kind(type, name), it) }
                } else {
                    enqueue(url, agent.orEmpty(), cookie, referrer, name, kind(type, name))
                }
            }
        }
    }

    private fun blobOrigin(url: String) = Urls.origin(url.removePrefix("blob:"))
    private fun plain(type: String?) = type.orEmpty().substringBefore(';').trim().ifEmpty { ANY }

    /** Many servers do not say what a file is, but its name does. */
    private fun kind(type: String?, name: String) = plain(type).takeIf { it != ANY && it != "binary/octet-stream" && it != "application/force-download" }
        ?: MimeTypeMap.getSingleton().getMimeTypeFromExtension(name.substringAfterLast('.', "").lowercase()) ?: ANY

    private fun enqueue(url: String, agent: String, cookie: String, referrer: String, name: String, type: String) {
        val request = try {
            DownloadManager.Request(Uri.parse(url)).setTitle(name).apply { if (type != ANY) setMimeType(type) }
                .setNotificationVisibility(DownloadManager.Request.VISIBILITY_VISIBLE_NOTIFY_COMPLETED)
                .setDestinationInExternalPublicDir(Environment.DIRECTORY_DOWNLOADS, name)
                .addRequestHeader("User-Agent", agent)
        } catch (_: Exception) {
            return app.notice("내려받을 수 없는 주소입니다")
        }
        if (cookie.isNotEmpty()) request.addRequestHeader("Cookie", cookie)
        if (referrer.isNotEmpty()) request.addRequestHeader("Referer", "$referrer/")
        val item = add(name, type)
        item.system = manager.enqueue(request)
        started(item)
    }

    private fun started(item: Item) {
        save()
        app.notice("내려받는 중: ${item.name}", "보기") { app.panel.show("downloads") }
        app.changed()
    }

    private fun ended(item: Item, state: String) {
        item.state = state
        save()
        app.changed()
        if (state == "done") app.notice("내려받았습니다: ${item.name}", "열기") { open(item.id) }
        if (state == "failed") app.notice("내려받지 못했습니다: ${item.name}")
    }

    /** To a place the user chose, which DownloadManager cannot write to. */
    private fun fetch(url: String, agent: String, cookie: String, referrer: String, name: String, type: String, to: Uri) {
        val item = add(name, type)
        item.uri = to.toString()
        started(item)
        worker.execute {
            val fine = try {
                val connection = connect(url, agent, cookie, referrer)
                item.size = connection.contentLengthLong
                connection.responseCode in 200..299 && app.contentResolver.openOutputStream(to, "w")!!.use { out ->
                    connection.inputStream.use { copy(item, it, out) }
                }
            } catch (_: Exception) {
                false
            }
            app.runOnUiThread { if (item.state == "running") ended(item, if (item.cancelled) "cancelled" else if (fine) "done" else "failed") }
        }
    }

    private fun connect(url: String, agent: String, cookie: String, referrer: String): HttpURLConnection {
        var at = URL(url)
        var hops = 0
        while (true) {
            val connection = at.openConnection() as HttpURLConnection
            connection.instanceFollowRedirects = false
            connection.setRequestProperty("User-Agent", agent)
            // The cookies are for the site they came from, not for where it leads.
            if (cookie.isNotEmpty() && at.host == URL(url).host && at.protocol == URL(url).protocol) {
                connection.setRequestProperty("Cookie", cookie)
            }
            if (referrer.isNotEmpty()) connection.setRequestProperty("Referer", "$referrer/")
            if (connection.responseCode !in 300..399 || ++hops > 10) return connection
            at = URL(at, connection.getHeaderField("Location"))
        }
    }

    // ---- pictures for other apps

    private val pictures = app.cacheDir.resolve("pictures")

    /** Fetches the picture for the clipboard or for sharing it. It is a file of ours for that long. */
    fun picture(tab: Tab, url: String, then: (Uri, String) -> Unit) {
        val agent = app.pages.phoneAgent
        val cookie = if (Urls.isWeb(url)) app.pages.cookies(tab).getCookie(url).orEmpty() else ""
        val referrer = Urls.origin(tab.url)
        val private = tab.private
        worker.execute {
            val made = try {
                val (bytes, type) = if (url.startsWith("data:")) decode(url) else {
                    val connection = connect(url, agent, cookie, referrer)
                    if (connection.responseCode !in 200..299) throw java.io.IOException()
                    connection.inputStream.use { read(it) } to plain(connection.contentType)
                }
                if (!type.startsWith("image/")) throw java.io.IOException()
                pictures.mkdirs()
                val now = System.currentTimeMillis()
                pictures.listFiles()?.filter { now - it.lastModified() > 60 * 60_000 }?.forEach { it.delete() }
                val ending = MimeTypeMap.getSingleton().getExtensionFromMimeType(type) ?: "img"
                val file = pictures.resolve("${if (private) PRIVATE else ""}$now.$ending")
                file.writeBytes(bytes)
                androidx.core.content.FileProvider.getUriForFile(app, "${app.packageName}.files", file) to type
            } catch (_: Exception) {
                null
            }
            app.runOnUiThread {
                // The private tabs may be closed by now, and what they left forgotten.
                if (private && tab !in app.tabs.all) forgetPictures()
                else if (made == null) app.notice("이미지를 가져오지 못했습니다")
                else then(made.first, made.second)
            }
        }
    }

    /** Those of private tabs. */
    fun forgetPictures() {
        pictures.listFiles()?.filter { it.name.startsWith(PRIVATE) }?.forEach { it.delete() }
    }

    private fun read(from: java.io.InputStream): ByteArray {
        val out = java.io.ByteArrayOutputStream()
        val buffer = ByteArray(64 * 1024)
        while (true) {
            val n = from.read(buffer)
            if (n < 0) return out.toByteArray()
            out.write(buffer, 0, n)
            if (out.size() > MOST_PICTURE) throw java.io.IOException()
        }
    }

    private fun copy(item: Item, from: java.io.InputStream, to: OutputStream): Boolean {
        val buffer = ByteArray(64 * 1024)
        while (!item.cancelled) {
            val n = from.read(buffer)
            if (n < 0) return item.size <= 0 || item.got == item.size
            to.write(buffer, 0, n)
            item.got += n
        }
        return false
    }

    // ---- files that pages make themselves

    /** The content of a data: URL, and its type. */
    private fun decode(url: String): Pair<ByteArray, String> {
        val head = url.substringBefore(',')
        val body = Uri.decode(url.substringAfter(',', ""))
        return (if (head.endsWith(";base64")) Base64.decode(body, Base64.DEFAULT) else body.toByteArray()) to
            plain(head.removePrefix("data:").substringBefore(";base64"))
    }

    private fun data(url: String, name: String) {
        val (bytes, type) = try {
            decode(url)
        } catch (_: Exception) {
            return app.notice("파일을 내려받지 못했습니다")
        }
        val out = made(name, type) ?: return
        out.second.use { it.write(bytes) }
        finish(out.first)
    }

    private val parts = HashMap<String, Pair<Item, OutputStream>>()

    fun part(tab: Tab, value: String) {
        val o = try { JSONObject(value) } catch (_: Exception) { return }
        val key = "${tab.id} ${o.optString("id")}"
        val open = parts[key] ?: (made(o.optString("name"), plain(o.optString("type"))) ?: return).also { parts[key] = it }
        try {
            open.second.write(Base64.decode(o.optString("data"), Base64.DEFAULT))
            if (!o.optBoolean("last")) return
            open.second.close()
            finish(open.first)
        } catch (_: Exception) {
            ended(open.first, "failed")
        }
        parts.remove(key)
    }

    private fun made(wanted: String, type: String): Pair<Item, OutputStream>? {
        val ending = MimeTypeMap.getSingleton().getExtensionFromMimeType(type)
        val name = clean(wanted).ifEmpty { "download" + if (ending == null) "" else ".$ending" }
        val values = ContentValues().apply {
            put(MediaStore.Downloads.DISPLAY_NAME, name)
            put(MediaStore.Downloads.MIME_TYPE, type)
            put(MediaStore.Downloads.IS_PENDING, 1)
        }
        return try {
            val uri = app.contentResolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values)!!
            val item = add(name, type)
            item.uri = uri.toString()
            item to app.contentResolver.openOutputStream(uri)!!
        } catch (_: Exception) {
            app.notice("파일을 저장하지 못했습니다")
            null
        }
    }

    private fun finish(item: Item) {
        val from = Uri.parse(item.uri)
        if (!app.data.flag("askDownload")) {
            app.contentResolver.update(from, ContentValues().apply { put(MediaStore.Downloads.IS_PENDING, 0) }, null, null)
            return ended(item, "done")
        }
        app.chooseWhere(item.name, item.type, {
            app.contentResolver.delete(from, null, null)
            ended(item, "cancelled")
        }) { to ->
            worker.execute {
                val fine = try {
                    app.contentResolver.openInputStream(from)!!.use { input -> app.contentResolver.openOutputStream(to, "w")!!.use { input.copyTo(it) } }
                    true
                } catch (_: Exception) {
                    false
                }
                app.contentResolver.delete(from, null, null)
                item.uri = to.toString()
                app.runOnUiThread { ended(item, if (fine) "done" else "failed") }
            }
        }
    }

    // ---- the list

    /** Asks the phone how far its downloads are. Whether any is still running. */
    fun refresh(): Boolean {
        val open = items.filter { it.state == "running" && it.system >= 0 }
        if (open.isNotEmpty()) {
            val found = mutableSetOf<Long>()
            manager.query(DownloadManager.Query().setFilterById(*open.map { it.system }.toLongArray())).use { c ->
                fun column(name: String) = c.getColumnIndexOrThrow(name)
                while (c.moveToNext()) {
                    val item = open.find { it.system == c.getLong(column(DownloadManager.COLUMN_ID)) } ?: continue
                    found += item.system
                    item.got = c.getLong(column(DownloadManager.COLUMN_BYTES_DOWNLOADED_SO_FAR))
                    item.size = c.getLong(column(DownloadManager.COLUMN_TOTAL_SIZE_BYTES))
                    when (c.getInt(column(DownloadManager.COLUMN_STATUS))) {
                        DownloadManager.STATUS_SUCCESSFUL -> ended(item, "done")
                        DownloadManager.STATUS_FAILED -> ended(item, "failed")
                    }
                }
            }
            open.filter { it.system !in found }.forEach { ended(it, "cancelled") }
        }
        return items.any { it.state == "running" }
    }

    fun json() = JSONArray(items.map {
        JSONObject().put("id", it.id).put("name", it.name).put("state", it.state).put("got", it.got)
            .put("size", it.size).put("time", it.time)
    })

    fun open(id: Int) {
        val item = items.find { it.id == id } ?: return
        val uri = if (item.system >= 0) manager.getUriForDownloadedFile(item.system) else Uri.parse(item.uri)
        if (uri == null) return app.notice("파일이 없습니다")
        val type = kind(item.type, item.name).takeIf { it != ANY }
            ?: (if (item.system >= 0) manager.getMimeTypeForDownloadedFile(item.system) else null) ?: ANY
        try {
            app.startActivity(Intent(Intent.ACTION_VIEW).setDataAndType(uri, type)
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION))
        } catch (_: Exception) {
            app.notice("이 파일을 열 수 있는 앱이 없습니다")
        }
    }

    fun cancel(id: Int) {
        val item = items.find { it.id == id && it.state == "running" } ?: return
        item.cancelled = true
        if (item.system >= 0) manager.remove(item.system)
        ended(item, "cancelled")
    }

    /** Only from the list; the files stay. */
    fun clear() {
        items.removeAll { it.state != "running" }
        save()
        app.changed()
    }

    companion object {
        private const val PRIVATE = "private-"
        private const val ANY = "application/octet-stream"
        private const val MOST_PICTURE = 30 shl 20

        /** A picture whose address does not say what it is: viewers look for themselves, but want the name of one. */
        fun pictureType(url: String): String? =
            if (MimeTypeMap.getSingleton().getMimeTypeFromExtension(MimeTypeMap.getFileExtensionFromUrl(url).lowercase())?.startsWith("image/") == true) null
            else "image/jpeg"

        fun clean(name: String) = name.replace(Regex("[\\\\/:*?\"<>|\\p{Cntrl}]"), "_").trim('.', ' ').take(120)

        /** The name in UTF-8, which URLUtil does not read. */
        fun fileName(url: String, disposition: String?, type: String?): String {
            val said = Regex("filename\\*\\s*=\\s*UTF-8''([^;]+)", RegexOption.IGNORE_CASE).find(disposition.orEmpty())
                ?.let { try { URLDecoder.decode(it.groupValues[1].replace("+", "%2B"), "UTF-8") } catch (_: Exception) { null } }
            return clean(said ?: URLUtil.guessFileName(url, disposition, type)).ifEmpty { "download" }
        }
    }
}
