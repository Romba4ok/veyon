package com.example.board_viewer

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.provider.OpenableColumns
import android.util.Log
import android.webkit.MimeTypeMap
import androidx.core.content.FileProvider
import java.io.EOFException
import java.io.File
import java.io.FileNotFoundException
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import java.util.concurrent.Executors
import org.json.JSONArray
import org.json.JSONObject

// Раздел «Файлы» (docs/PROTOCOL.md §6, §8): отправка файлов доски на привязанный ПК (POST /files/put) и история передач в обе стороны.
// Файлы выбираются системным окном (SAF, ACTION_OPEN_DOCUMENT): широкие разрешения не нужны.
// Передачи идут по одной в своём потоке и показ экрана не блокируют; на время показа скорость ограничена (Share.throttled).
object Share {
    private const val TAG = "Share"
    private const val MAX_LOG = 200
    private const val LIMIT_BPS = 1_000_000L // потолок, пока идёт показ: поток экрана занимает около 1 МБ/с
    private lateinit var app: Context
    private val exec = Executors.newSingleThreadExecutor { Thread(it, "share").apply { isDaemon = true } }
    private val cancelled = HashSet<String>()
    private val items = ArrayList<JSONObject>() // новые сверху; поля: id, dir (out|in), host_id, host, name, size, sent, status, phase, error, time, path

    /** Идёт показ экрана на этой доске: передача замедляется (Dart сообщает через shareThrottle). */
    @Volatile
    var throttled = false

    @Synchronized
    fun init(ctx: Context) {
        if (::app.isInitialized) return
        app = ctx.applicationContext
        try {
            val a = JSONArray(prefs().getString("log", "[]"))
            for (i in 0 until a.length()) items.add(a.getJSONObject(i))
        } catch (e: Exception) {
            Log.w(TAG, "история не прочитана")
        }
        // приложение закрыли посреди передачи: такие записи уже не идут
        var dirty = false
        for (j in items) {
            if (j.optString("status") == "queued" || j.optString("status") == "sending") {
                j.put("status", "error").put("error", "interrupted")
                dirty = true
            }
        }
        if (dirty) save()
    }

    private fun prefs() = app.getSharedPreferences("share", Context.MODE_PRIVATE)

    private fun save() {
        val kept = ShareLogic.trim(items.toList(), MAX_LOG) { it.optString("status") !in setOf("queued", "sending") }
        items.clear()
        items.addAll(kept)
        prefs().edit().putString("log", JSONArray(items).toString()).apply()
    }

    private fun toMap(j: JSONObject): Map<String, Any?> = j.keys().asSequence().associateWith { j.opt(it) }

    @Synchronized
    fun list(): List<Map<String, Any?>> = items.map { toMap(it) }

    @Synchronized
    private fun find(id: String): JSONObject? = items.firstOrNull { it.optString("id") == id }

    private fun changed(j: JSONObject) = HostLink.fire("shareChanged", toMap(j))

    // ---------- приём от ПК: запись в историю ----------

    @Synchronized
    fun recordIncoming(hostId: String, host: String, file: File) {
        val j = JSONObject().put("id", "in-${System.nanoTime()}").put("dir", "in").put("host_id", hostId).put("host", host)
            .put("name", file.name).put("size", file.length()).put("sent", file.length()).put("status", "done").put("phase", "")
            .put("error", "").put("time", System.currentTimeMillis()).put("path", file.absolutePath)
        items.add(0, j)
        save()
        changed(j)
    }

    // ---------- отправка на ПК ----------

    /** Выбранные в системном окне файлы -> очередь отправки на [hostId]. */
    fun enqueue(hostId: String, uris: List<Uri>) {
        val host = HostLink.get(hostId)?.name ?: return
        for (u in uris) {
            try {
                app.contentResolver.takePersistableUriPermission(u, Intent.FLAG_GRANT_READ_URI_PERMISSION) // для «Повторить»
            } catch (_: Exception) {
            }
            var name = "file"
            var size = -1L
            try {
                app.contentResolver.query(u, arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE), null, null, null)?.use { c ->
                    if (c.moveToFirst()) {
                        c.getString(0)?.let { name = it }
                        if (!c.isNull(1)) size = c.getLong(1)
                    }
                }
            } catch (_: Exception) {
            }
            val j = JSONObject().put("id", "out-${System.nanoTime()}").put("dir", "out").put("host_id", hostId).put("host", host)
                .put("name", name).put("size", size).put("sent", 0).put("status", "queued").put("phase", "").put("error", "")
                .put("time", System.currentTimeMillis()).put("path", u.toString())
            synchronized(this) {
                items.add(0, j)
                save()
            }
            changed(j)
            val id = j.getString("id")
            exec.execute { upload(id) }
        }
    }

    @Synchronized
    fun retry(id: String): Boolean {
        val j = find(id)?.takeIf { it.optString("dir") == "out" && it.optString("status") in setOf("error", "canceled") } ?: return false
        j.put("status", "queued").put("error", "").put("sent", 0).put("phase", "").put("time", System.currentTimeMillis())
        cancelled.remove(id)
        save()
        changed(j)
        exec.execute { upload(id) }
        return true
    }

    @Synchronized
    fun cancel(id: String) {
        val j = find(id) ?: return
        when (j.optString("status")) {
            "queued" -> finish(j, "canceled", "")
            "sending" -> cancelled.add(id) // поток передачи сам увидит это между кусками
        }
    }

    @Synchronized
    fun delete(id: String) {
        val j = find(id) ?: return
        if (j.optString("status") in setOf("queued", "sending")) return
        items.remove(j)
        save()
    }

    /** Убирает из списка все законченные передачи (сами файлы остаются). */
    @Synchronized
    fun clear() {
        items.removeAll { it.optString("status") !in setOf("queued", "sending") }
        save()
    }

    @Synchronized
    private fun finish(j: JSONObject, status: String, error: String) {
        j.put("status", status).put("error", error).put("phase", "")
        if (status == "done") j.put("sent", j.optLong("size"))
        save()
        changed(j)
    }

    private fun isCancelled(id: String) = synchronized(this) { id in cancelled }

    private class Cancel : Exception()

    private fun upload(id: String) {
        val j = synchronized(this) { find(id)?.takeIf { it.optString("status") == "queued" } } ?: return
        val hostId = j.optString("host_id")
        synchronized(this) { j.put("status", "sending").put("phase", "hash").put("sent", 0) }
        changed(j)
        var conn: HttpURLConnection? = null
        try {
            val uri = Uri.parse(j.optString("path"))
            val buf = ByteArray(64 * 1024)
            // проход 1: sha256 и точный размер (размер из системного окна бывает неизвестен)
            val md = MessageDigest.getInstance("SHA-256")
            var total = 0L
            (app.contentResolver.openInputStream(uri) ?: throw FileNotFoundException()).use { ins ->
                while (true) {
                    if (isCancelled(id)) throw Cancel()
                    val n = ins.read(buf)
                    if (n < 0) break
                    md.update(buf, 0, n)
                    total += n
                }
            }
            val sha = HostCrypto.hex(md.digest())
            synchronized(this) { j.put("size", total).put("phase", "send") }
            changed(j)
            // тело уходит только к ПК, доказавшему, что знает K (§2а)
            HostLink.verifyHost(hostId)?.let { v ->
                finish(j, "error", when (v) { "unverified" -> "unverified"; "revoked" -> "revoked"; else -> "net" })
                return
            }
            val url = HostLink.filesUrl(hostId, j.optString("name"), total, sha) ?: kotlin.run {
                finish(j, "error", "revoked")
                return
            }
            // проход 2: тело запроса потоком, без буферизации в памяти
            conn = URL(url).openConnection() as HttpURLConnection
            conn.requestMethod = "POST"
            conn.connectTimeout = 10_000
            conn.readTimeout = 60_000 // ПК после последнего байта ещё сверяет sha256 и переименовывает файл
            conn.doOutput = true
            conn.useCaches = false
            conn.instanceFollowRedirects = false
            conn.setFixedLengthStreamingMode(total)
            val th = ShareLogic.Throttle(LIMIT_BPS)
            var sent = 0L
            var lastTick = 0L
            (app.contentResolver.openInputStream(uri) ?: throw FileNotFoundException()).use { ins ->
                conn.outputStream.use { out ->
                    while (sent < total) {
                        if (isCancelled(id)) throw Cancel()
                        val n = ins.read(buf, 0, minOf(buf.size.toLong(), total - sent).toInt())
                        if (n < 0) throw EOFException() // файл стал короче, чем при подсчёте sha256
                        out.write(buf, 0, n)
                        sent += n
                        val now = System.currentTimeMillis()
                        if (throttled) {
                            val d = th.delay(now, n)
                            if (d > 0) Thread.sleep(d)
                        }
                        if (now - lastTick >= 250) {
                            lastTick = now
                            synchronized(this) { j.put("sent", sent) }
                            changed(j)
                        }
                    }
                }
            }
            val st = conn.responseCode
            val text = (if (st >= 400) conn.errorStream else conn.inputStream)?.use { HostLink.readCapped(it, 4096) } ?: ""
            val code = ShareLogic.errorCode(st, text)
            if (code == "revoked") HostLink.denied(hostId, st, text)
            finish(j, if (code == "ok") "done" else "error", if (code == "ok") "" else code)
        } catch (e: Cancel) {
            finish(j, "canceled", "")
        } catch (e: FileNotFoundException) {
            finish(j, "error", "gone") // файл удалён или доступ к нему потерян
        } catch (e: SecurityException) {
            finish(j, "error", "gone")
        } catch (e: EOFException) {
            finish(j, "error", "changed")
        } catch (e: Exception) {
            Log.w(TAG, "передача не удалась: ${e.javaClass.simpleName}")
            finish(j, "error", "net")
        } finally {
            synchronized(this) { cancelled.remove(id) }
            conn?.disconnect()
        }
    }

    // ---------- открыть файл ----------

    /** null - открыто; иначе код: gone (файла нет), noapp (нет приложения для такого файла). */
    fun open(id: String): String? {
        val j = synchronized(this) { find(id) } ?: return "gone"
        val path = j.optString("path")
        val uri: Uri
        val name = j.optString("name")
        if (j.optString("dir") == "in") {
            val f = File(path)
            if (!f.isFile) return "gone"
            uri = FileProvider.getUriForFile(app, app.packageName + ".files", f)
        } else {
            uri = Uri.parse(path)
        }
        val ext = name.substringAfterLast('.', "").lowercase()
        val mime = MimeTypeMap.getSingleton().getMimeTypeFromExtension(ext) ?: "*/*"
        val i = Intent(Intent.ACTION_VIEW).setDataAndType(uri, mime)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_ACTIVITY_NEW_TASK)
        return try {
            app.startActivity(i)
            null
        } catch (e: android.content.ActivityNotFoundException) {
            "noapp"
        } catch (e: Exception) {
            Log.w(TAG, "файл не открылся: ${e.javaClass.simpleName}")
            "gone"
        }
    }
}
