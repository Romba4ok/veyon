package com.example.board_viewer

import android.content.Context
import android.content.Intent
import android.os.Build
import android.os.Environment
import android.provider.Settings
import android.util.Log
import java.io.File
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import java.security.SecureRandom
import org.json.JSONArray
import org.json.JSONObject

// Привязки этой доски к ПК (Host) по docs/PROTOCOL.md: хранилище ключей, сопряжение, подписанные запросы к Host,
// проверка запросов Host -> доска (/h/*). Dart видит только MethodChannel "caspian/host" (MainActivity); ключи наружу не выходят.
// Криптография - в HostCrypto (проверяется JVM-тестом), здесь всё, что требует Android и сети.
object HostLink {
    private const val TAG = "HostLink"
    private const val PROTO = 1
    private const val MAX_FILE = 2L shl 30 // 2 ГБ: больше доска не принимает (413)
    private val ADDR = Regex("""\d{1,3}(\.\d{1,3}){3}:\d{1,5}""")
    private val rnd = SecureRandom()
    private lateinit var app: Context

    fun init(ctx: Context) {
        if (!::app.isInitialized) app = ctx.applicationContext
        Share.init(ctx)
    }

    // Приватное хранилище: h:<host_id> - привязка (JSON), n:<host_id> - последний наш номер запроса,
    // m:<host_id> - самый новый номер от Host (Guard переживает перезагрузку)
    // shortcut: ключи K лежат в приватных SharedPreferences без шифрования Keystore; защита - песочница приложения.
    private fun prefs() = app.getSharedPreferences("hosts", Context.MODE_PRIVATE)

    class Binding(val id: String, val name: String, val key: String, val addr: String, val perms: List<String>, val synced: Long)

    private fun read(id: String): Binding? {
        val s = prefs().getString("h:$id", null) ?: return null
        return try {
            val j = JSONObject(s)
            Binding(id, j.optString("name"), j.getString("key"), j.optString("addr"), strings(j.optJSONArray("perms")), j.optLong("synced"))
        } catch (_: Exception) {
            null
        }
    }

    private fun write(b: Binding) {
        val j = JSONObject().put("name", b.name).put("key", b.key).put("addr", b.addr)
            .put("perms", JSONArray(b.perms)).put("synced", b.synced)
        prefs().edit().putString("h:${b.id}", j.toString()).apply()
    }

    private fun strings(a: JSONArray?): List<String> = if (a == null) emptyList() else List(a.length()) { a.optString(it) }

    @Synchronized
    fun list(): List<Binding> =
        prefs().all.keys.filter { it.startsWith("h:") }.mapNotNull { read(it.substring(2)) }.sortedBy { it.name.lowercase() }

    @Synchronized
    fun get(id: String): Binding? = read(id)

    fun toMap(b: Binding): Map<String, Any?> =
        mapOf("host_id" to b.id, "name" to b.name, "addr" to b.addr, "perms" to b.perms, "synced_at" to b.synced)

    @Synchronized
    fun remove(id: String) {
        prefs().edit().remove("h:$id").remove("n:$id").remove("m:$id").apply()
        guards.remove(id)
        authed.keys.removeAll { it.startsWith("$id|") }
    }

    @Synchronized
    fun setAddr(id: String, addr: String): Boolean {
        val b = read(id) ?: return false
        if (!ADDR.matches(addr)) return false
        if (b.addr != addr) write(Binding(id, b.name, b.key, addr, b.perms, b.synced))
        return true
    }

    // ---------- события для Dart ----------
    // Dart сообщает "ready", когда повесил обработчик; до этого события ждут здесь (Host мог прислать /h/cast, пока приложение запускалось).
    private var emit: ((String, Map<String, Any?>) -> Unit)? = null
    private val pending = ArrayList<Pair<String, Map<String, Any?>>>()

    @Synchronized
    fun ready(e: (String, Map<String, Any?>) -> Unit) {
        emit = e
        pending.forEach { e(it.first, it.second) }
        pending.clear()
    }

    @Synchronized
    fun detach() {
        emit = null
    }

    @Synchronized
    fun fire(method: String, args: Map<String, Any?>) {
        val e = emit
        if (e != null) return e(method, args)
        pending.removeAll { it.first == method && method != "fileReceived" } // показ: важна только последняя команда; список передач Dart читает сам (shareList)
        if (pending.size < 20) pending.add(method to args)
    }

    // ---------- подпись запросов к Host (§2) ----------

    // n - микросекунды Unix-времени, строго растут; последнее значение хранится, чтобы не повториться после перезапуска и скачка часов
    @Synchronized
    private fun nextN(id: String): Long {
        val n = maxOf(System.currentTimeMillis() * 1000, prefs().getLong("n:$id", 0L) + 1)
        prefs().edit().putLong("n:$id", n).apply()
        return n
    }

    // имя доски, как её видит ПК при привязке: название устройства из настроек, иначе модель
    private fun deviceName(): String = Settings.Global.getString(app.contentResolver, "device_name") ?: Build.MODEL

    private fun devId(): String = (Settings.Secure.getString(app.contentResolver, Settings.Secure.ANDROID_ID) ?: "").take(32)

    // a - адрес Host, на который уходит запрос (v1.1, H1): входит в подпись, и подпись нельзя переслать другому ПК
    private fun signed(b: Binding, path: String, params: Map<String, String>): Map<String, String> =
        HostCrypto.sign(b.key, path, params + mapOf("d" to devId(), "n" to nextN(b.id).toString(), "a" to b.addr))

    // ---------- проверка подлинности Host (§2а) ----------
    // До того как доска отдаёт данные или открывает поток, ПК обязан доказать, что знает K: /host/info?c=<случайное> -> x.
    // Успех помнится 60 с на пару (host_id, адрес); опрос info (heartbeat) проверяет x каждый раз.
    private const val AUTH_MS = 60_000L
    private val authed = HashMap<String, Long>() // "id|addr" -> до какого момента (elapsedRealtime) проверка действует

    // GET /host/info с вызовом c; третье значение - x сошёлся (только при 200)
    private fun askInfo(b: Binding): Triple<Int, String, Boolean> {
        val c = HostCrypto.hex(ByteArray(16).also { rnd.nextBytes(it) })
        val (st, text) = http("GET", "http://${b.addr}/host/info?" + HostCrypto.query(signed(b, "/host/info", mapOf("c" to c))), null, 10_000)
        val ok = st == 200 && try {
            HostCrypto.xOk(b.key, "host", c, b.addr, JSONObject(text).optString("x").ifEmpty { null }) // старый ПК без x - провал
        } catch (_: Exception) {
            false
        }
        synchronized(authed) {
            if (ok) authed["${b.id}|${b.addr}"] = android.os.SystemClock.elapsedRealtime() + AUTH_MS else authed.remove("${b.id}|${b.addr}")
        }
        return Triple(st, text, ok)
    }

    /** null - ПК подтверждён; иначе код: none (нет привязки/адреса), revoked, net, unverified, либо текст отказа ПК. */
    fun verifyHost(id: String): String? {
        val b = get(id)?.takeIf { it.addr.isNotEmpty() } ?: return "none"
        val till = synchronized(authed) { authed["${b.id}|${b.addr}"] } ?: 0L
        if (android.os.SystemClock.elapsedRealtime() < till) return null
        val (st, text, ok) = askInfo(b)
        if (denied(id, st, text)) return "revoked"
        if (st == 0) return "net"
        if (st != 200) return text.trim().ifEmpty { "http $st" }
        return if (ok) null else "unverified"
    }

    /** Подписанный адрес потока: http://ip:порт/stream?d&n&s. На каждое (пере)подключение плеера - новый вызов, новый n. Не из главного потока. Ошибка - {error: код verifyHost}. */
    fun streamUrl(id: String): Map<String, Any?> {
        verifyHost(id)?.let { return mapOf("error" to it) }
        val b = get(id) ?: return mapOf("error" to "none")
        return mapOf("url" to "http://${b.addr}/stream?" + HostCrypto.query(signed(b, "/stream", emptyMap())))
    }

    /** Подписанный запрос к Host. Тело (JSON) входит в подпись через bh. Возвращает {status, body[, revoked | unverified]}. */
    fun request(id: String, method: String, path: String, params: Map<String, String>, body: String?): Map<String, Any?> {
        val b = get(id) ?: return mapOf("status" to 0, "body" to "unknown host", "revoked" to true)
        if (!(path.startsWith("/ctl/") || path.startsWith("/files/"))) return mapOf("status" to 0, "body" to "bad path")
        if (b.addr.isEmpty()) return mapOf("status" to 0, "body" to "no addr")
        // сеанс /ctl и файлы - только к подтверждённому ПК; подмена не получит ни одного события
        when (val v = verifyHost(id)) {
            null -> {}
            "unverified" -> return mapOf("status" to 0, "body" to "unverified", "unverified" to true)
            "revoked" -> return mapOf("status" to 403, "body" to "revoked", "revoked" to true)
            else -> return mapOf("status" to 0, "body" to v)
        }
        val bytes = body?.toByteArray(Charsets.UTF_8)
        // d, n, s, bh, a принадлежат протоколу: Dart их подменить не может
        val p = params.filterKeys { it !in setOf("d", "n", "s", "bh", "a") } +
            (if (bytes != null) mapOf("bh" to HostCrypto.hex(HostCrypto.sha256(bytes))) else emptyMap())
        val url = "http://${b.addr}$path?" + HostCrypto.query(signed(b, path, p))
        val (st, text) = http(method, url, bytes, 10_000)
        if (denied(id, st, text)) return mapOf("status" to st, "body" to text, "revoked" to true)
        return mapOf("status" to st, "body" to text)
    }

    /** Ответ ПК «отозвано / устройство неизвестно»: привязка удаляется, Dart получает revoked. true - так и было. */
    fun denied(id: String, st: Int, text: String): Boolean {
        if (st != 403 || !isRevoked(text)) return false
        remove(id)
        fire("revoked", mapOf("host_id" to id))
        return true
    }

    /** Подписанный адрес POST /files/put (§6): sha256 всего файла входит в подпись, bh не используется. Перед вызовом - verifyHost. */
    fun filesUrl(id: String, name: String, size: Long, sha: String): String? {
        val b = get(id)?.takeIf { it.addr.isNotEmpty() } ?: return null
        return "http://${b.addr}/files/put?" + HostCrypto.query(signed(b, "/files/put", mapOf("name" to name, "size" to "$size", "sha" to sha)))
    }

    private fun isRevoked(t: String) = t.trim().let { it.startsWith("revoked") || it.startsWith("unknown device") }

    /** Опрос /host/info (он же heartbeat): обновляет копию прав и проверяет x. Ошибка - {error: revoked|proto|net|unverified|<текст отказа>}. */
    fun info(id: String): Map<String, Any?> {
        val b = get(id) ?: return mapOf("error" to "revoked")
        if (b.addr.isEmpty()) return mapOf("error" to "net")
        val (st, text, ok) = askInfo(b)
        if (denied(id, st, text)) return mapOf("error" to "revoked")
        if (st == 0) return mapOf("error" to "net")
        if (st != 200) return mapOf("error" to text.trim().ifEmpty { "http $st" })
        if (!ok) return mapOf("error" to "unverified")
        return try {
            val j = JSONObject(text)
            if (j.optInt("proto", 0) != PROTO) return mapOf("error" to "proto") // чужая мажорная версия: защищённые функции не работают
            val perms = strings(j.optJSONArray("perms"))
            synchronized(this) {
                val cur = read(id)
                if (cur != null) write(Binding(id, j.optString("name", cur.name).ifEmpty { cur.name }, cur.key, cur.addr, perms, System.currentTimeMillis()))
            }
            mapOf(
                "host_id" to id, "name" to j.optString("name"), "version" to j.optString("version"), "proto" to PROTO,
                "perms" to perms, "expires" to (if (j.isNull("expires")) null else j.opt("expires")),
                "streaming" to j.optBoolean("streaming"), "control_free" to j.optBoolean("control_free", true),
                "features" to strings(j.optJSONArray("features")),
            )
        } catch (e: Exception) {
            mapOf("error" to "bad reply")
        }
    }

    // Самый простой HTTP-клиент: статус и текст тела (ошибочные коды тоже читаем)
    // track - запрос сопряжения: cancelPair() может оборвать его из другого потока
    private fun http(method: String, url: String, body: ByteArray?, readTimeout: Int, json: Boolean = body != null, track: Boolean = false): Pair<Int, String> {
        val c = URL(url).openConnection() as HttpURLConnection
        return try {
            c.requestMethod = method
            c.connectTimeout = 10_000
            c.readTimeout = readTimeout
            c.useCaches = false
            c.instanceFollowRedirects = false // редирект унёс бы подписанный запрос на другой адрес
            if (track) cur = c
            if (body != null) {
                c.doOutput = true
                if (json) c.setRequestProperty("Content-Type", "application/json")
                c.setFixedLengthStreamingMode(body.size)
                c.outputStream.use { it.write(body) }
            }
            val st = c.responseCode
            val s = (if (st >= 400) c.errorStream else c.inputStream)
            st to (s?.use { readCapped(it, MAX_REPLY) } ?: "")
        } catch (e: Exception) {
            Log.w(TAG, "запрос к ПК не удался: ${e.javaClass.simpleName}")
            0 to ""
        } finally {
            if (track) cur = null
            c.disconnect()
        }
    }

    private const val MAX_REPLY = 1 shl 20 // ответ ПК читаем не больше 1 МБ: остальное отбрасывается

    // Читает не больше [max] байт (лишнее не копится в памяти), без нестрогого декодирования хвоста
    fun readCapped(s: InputStream, max: Int): String {
        val out = java.io.ByteArrayOutputStream()
        val buf = ByteArray(8192)
        while (out.size() < max) {
            val n = s.read(buf, 0, minOf(buf.size, max - out.size()))
            if (n < 0) break
            out.write(buf, 0, n)
        }
        return String(out.toByteArray(), Charsets.UTF_8)
    }

    // ---------- сопряжение (§5) ----------

    @Volatile private var cur: HttpURLConnection? = null
    @Volatile private var cancelled = false

    /** Кнопка «Отмена» на экране сопряжения: обрывает ожидание решения на ПК, pair() вернёт ошибку cancel. */
    fun cancelPair() {
        cancelled = true
        try {
            cur?.disconnect()
        } catch (_: Exception) {
        }
    }

    private fun fail(e: String) = mapOf("ok" to false, "error" to e)

    /**
     * Блокирует до решения на ПК (до ~95 с): вызывать только не из главного потока.
     * Ошибки: addr, code, net, off (окно сопряжения закрыто), limit, bad_code, denied, timeout, tag (ПК не знает код), proto.
     */
    fun pair(addr: String, code: String): Map<String, Any?> {
        if (!ADDR.matches(addr)) return fail("addr")
        if (!Regex("""\d{6}""").matches(code)) return fail("code")
        cancelled = false
        try {
            val a = HostCrypto.newPrivate(rnd)
            val ua = HostCrypto.pub(a)
            val ver = try {
                @Suppress("DEPRECATION")
                app.packageManager.getPackageInfo(app.packageName, 0).versionName ?: ""
            } catch (_: Exception) {
                ""
            }
            val begin = JSONObject().put("dev_id", devId()).put("name", deviceName()).put("model", Build.MODEL)
                .put("app", ver).put("A", ua)
            val (st, text) = http("POST", "http://$addr/pair/begin", begin.toString().toByteArray(), 10_000, track = true)
            if (cancelled) return fail("cancel")
            if (st == 0) return fail("net")
            if (st == 403) return fail("off")
            if (st == 429 || st == 409) return fail("limit")
            if (st != 200) return fail("proto")
            val j = JSONObject(text)
            val pairId = j.getString("pair_id")
            val nh = j.getString("nh")
            val ub = j.getString("B")
            val hostId = j.getString("host_id")
            if (!Regex("[0-9a-f]{1,64}").matches(pairId) || !Regex("[0-9a-f]{1,64}").matches(nh) ||
                !Regex("[0-9a-f]{1,520}").matches(ub) || !Regex("[0-9A-Za-z_-]{1,64}").matches(hostId)
            ) return fail("proto")
            val b = java.math.BigInteger(ub, 16)
            if (!HostCrypto.peerOk(b)) return fail("proto")
            val t = HostCrypto.transcript(pairId, nh, ua, ub)
            val s = HostCrypto.shared(b, a)
            val mk = HostCrypto.mk(s, code, t)
            fire("pairSas", mapOf("sas" to HostCrypto.sas(mk, t))) // человек сверяет с окном подтверждения на ПК
            val fin = JSONObject().put("pair_id", pairId).put("proof", HostCrypto.proof(mk, t))
            // ПК ждёт решения человека до 90 с
            val (st2, text2) = http("POST", "http://$addr/pair/finish", fin.toString().toByteArray(), 95_000, track = true)
            if (cancelled) return fail("cancel")
            if (st2 == 0) return fail("net")
            if (st2 == 403) return fail(if (text2.contains("pairing off")) "off" else "bad_code")
            if (st2 == 429) return fail("limit")
            if (st2 != 200) return fail("proto")
            val r = JSONObject(text2)
            when (r.optString("status")) {
                "denied" -> return fail("denied")
                "timeout" -> return fail("timeout")
                "ok" -> {}
                else -> return fail("proto")
            }
            if (r.optString("host_id") != hostId) return fail("tag")
            val k = HostCrypto.openKey(mk, t, r.getString("ct"), r.getString("tag"), hostId) ?: return fail("tag")
            val name = r.optString("host_name").ifEmpty { j.optString("host_name") }.ifEmpty { addr.substringBefore(':') }
            synchronized(this) { write(Binding(hostId, name, k, addr, strings(r.optJSONArray("perms")), System.currentTimeMillis())) }
            return mapOf("ok" to true, "host_id" to hostId, "name" to name)
        } catch (e: Exception) {
            Log.w(TAG, "сопряжение не удалось: ${e.javaClass.simpleName}")
            return fail(if (cancelled) "cancel" else "proto")
        }
    }

    // ---------- запросы Host -> доска, /h/* (§8) ----------

    private val guards = HashMap<String, Sign.Guard>()

    // Подпись ключом K Host'а, параметр h вместо d, отдельный maxN на каждого Host (хранится на диске)
    @Synchronized
    private fun verified(path: String, params: Map<String, String>): Binding? {
        val b = params["h"]?.let { read(it) } ?: return null
        val n = params["n"]?.toLongOrNull() ?: return null
        val sig = Sign.hmac(b.key, Sign.canon(path, params))
        if (!MessageDigest.isEqual(sig.toByteArray(), (params["s"] ?: "").lowercase().toByteArray())) return null
        val g = guards.getOrPut(b.id) { Sign.Guard(prefs().getLong("m:${b.id}", 0L)) }
        val before = g.maxN
        if (!g.accept(n)) return null
        if (g.maxN != before) prefs().edit().putLong("m:${b.id}", g.maxN).apply()
        return b
    }

    /** Обрабатывает запросы пространства /h/ (без звёздочки: она открыла бы вложенный комментарий). [ins] стоит сразу после заголовков, [len] - Content-Length (-1, если нет), [ip] - адрес Host. Код и текст ответа. */
    fun inbound(method: String, path: String, params: Map<String, String>, ins: InputStream, len: Long, ip: String, local: String): Pair<Int, String> {
        // §2а: запрос предназначен именно этому сокету; проверка ДО траты номера n, чтобы чужой запрос не сжёг его
        if (params["a"] != local) {
            Log.w(TAG, "/h/ отвергнут: чужой адрес ($ip)")
            return 403 to "bad addr"
        }
        val b = verified(path, params)
        if (b == null) {
            Log.w(TAG, "/h/ отвергнут: подпись, повтор или неизвестный Host ($ip)")
            return 403 to "bad sig"
        }
        return when (path) {
            "/h/cast" -> {
                val port = params["p"]?.toIntOrNull()?.takeIf { it in 1..65535 } ?: return 400 to "bad port"
                // Host открывает показ на доске: адрес запоминаем по ip источника запроса и порту, который он прислал
                setAddr(b.id, "$ip:$port")
                fire("castRequested", mapOf("host_id" to b.id, "addr" to "$ip:$port"))
                bringToFront()
                200 to "ok"
            }
            "/h/hello" -> {
                val c = params["c"] ?: ""
                if (!Regex("[0-9a-f]{32}").matches(c)) 400 to "bad c" else 200 to """{"x":"${HostCrypto.proveX(b.key, "board", c, local)}"}""" // JSON, как ждёт pc/host.py: verify_board
            }
            "/h/stop" -> {
                fire("stopRequested", mapOf("host_id" to b.id))
                200 to "ok"
            }
            "/h/files/put" -> if (method == "POST") receive(b, params, ins, len) else 405 to "POST only"
            else -> 404 to "not found"
        }
    }

    private fun bringToFront() {
        try {
            val i = Intent(app, MainActivity::class.java)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_REORDER_TO_FRONT)
            app.startActivity(i)
        } catch (e: Exception) {
            Log.w(TAG, "приложение не открылось", e)
        }
    }

    // Файл Host -> доска: в папку приложения (широкие права не нужны), .part -> rename после сверки sha256
    private fun receive(b: Binding, params: Map<String, String>, ins: InputStream, len: Long): Pair<Int, String> {
        val size = params["size"]?.toLongOrNull()?.takeIf { it >= 0 } ?: return 400 to "bad size"
        val sha = (params["sha"] ?: "").lowercase()
        if (!Regex("[0-9a-f]{64}").matches(sha) || len != size) return 400 to "bad request"
        if (size > MAX_FILE) return 413 to "too large"
        val dir = File(app.getExternalFilesDir(Environment.DIRECTORY_DOWNLOADS), "CaspianShare")
        if (!(dir.isDirectory || dir.mkdirs()) || dir.usableSpace < size + (50L shl 20)) return 507 to "no space"
        val clean = HostCrypto.safeName(params["name"] ?: "")
        val ext = clean.substringAfterLast('.', "").let { if (it.isEmpty() || it == clean) "" else ".$it" }
        val stem = clean.removeSuffix(ext)
        var target = File(dir, clean)
        var i = 2
        while (target.exists() || File(dir, target.name + ".part").exists()) target = File(dir, "$stem (${i++})$ext")
        val part = File(dir, target.name + ".part")
        try {
            val md = MessageDigest.getInstance("SHA-256")
            part.outputStream().use { o ->
                val buf = ByteArray(64 * 1024)
                var left = size
                while (left > 0) {
                    val n = ins.read(buf, 0, minOf(buf.size.toLong(), left).toInt())
                    if (n < 0) throw java.io.EOFException()
                    md.update(buf, 0, n)
                    o.write(buf, 0, n)
                    left -= n
                }
            }
            if (HostCrypto.hex(md.digest()) != sha) {
                part.delete()
                return 422 to "bad sha"
            }
            if (!part.renameTo(target)) {
                part.delete()
                return 500 to "rename failed"
            }
        } catch (e: Exception) {
            part.delete()
            Log.w(TAG, "файл не принят: ${e.javaClass.simpleName}")
            return 500 to "receive failed"
        }
        Share.recordIncoming(b.id, b.name, target)
        fire("fileReceived", mapOf("host_id" to b.id, "name" to target.name, "size" to size))
        return 200 to "ok"
    }
}
