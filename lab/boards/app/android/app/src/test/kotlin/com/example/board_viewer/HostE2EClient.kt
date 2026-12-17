package com.example.board_viewer

import java.io.File
import java.io.FileDescriptor
import java.io.FileOutputStream
import java.io.InputStream
import java.io.PrintStream
import java.math.BigInteger
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLDecoder
import java.security.MessageDigest
import java.security.SecureRandom
import java.util.concurrent.atomic.AtomicLong

// Сквозной тест Kotlin <-> Python (pc/test_e2e.py): настоящие Sign.kt, HostCrypto.kt, ShareLogic.kt; шаги HostLink
// (pair, signed, askInfo/verifyHost, request, streamUrl, filesUrl, verified/inbound) повторены БЕЗ Android: сам HostLink
// требует Context, SharedPreferences, org.json и Settings, на JVM не запускается. Если HostLink.kt изменится - клон надо сверить.
// Команды читаются из stdin по одной в строке (поля через TAB), ответы - в stdout строками "ТЕГ<TAB>поля".
//   kotlinc Sign.kt HostCrypto.kt ShareLogic.kt HostE2EClient.kt -include-runtime -d e2e.jar && java -jar e2e.jar
object E2E {
    private val ADDR = Regex("""\d{1,3}(\.\d{1,3}){3}:\d{1,5}""")
    private val out = PrintStream(FileOutputStream(FileDescriptor.out), true, "UTF-8")
    private val rnd = SecureRandom()
    var addr = ""
    var hostId = ""
    var key = ""
    var devId = "kt0123456789abcd"
    var fakeA: String? = null // подменить a в подписи (чужой адрес Host)
    private var lastN = 0L
    private var lastUrl = ""
    private var lastMethod = "GET"
    private var lastBody: ByteArray? = null
    val streamBytes = AtomicLong(0)
    private var authedUntil = 0L // как HostLink.authed (одна привязка)
    private val guard = Sign.Guard(0) // как HostLink.guards: запросы Host -> доска
    var verifyCalls = 0

    @Synchronized
    fun say(vararg p: Any?) {
        out.println(p.joinToString("\t") { it.toString().replace("\n", " ").replace("\r", " ").replace("\t", " ") })
        out.flush()
    }

    // как HostLink.nextN
    @Synchronized
    private fun nextN(): Long {
        val n = maxOf(System.currentTimeMillis() * 1000, lastN + 1)
        lastN = n
        return n
    }

    // как HostLink.signed
    private fun signed(path: String, params: Map<String, String>): Map<String, String> =
        HostCrypto.sign(key, path, params + mapOf("d" to devId, "n" to nextN().toString(), "a" to (fakeA ?: addr)))

    private fun field(t: String, k: String): String =
        Regex("\"$k\":\\s*\"((?:[^\"\\\\]|\\\\.)*)\"").find(t)?.groupValues?.get(1) ?: ""

    // как HostLink.http: статус и текст тела (ошибочные коды тоже читаем)
    private fun http(method: String, url: String, body: ByteArray?, readTimeout: Int): Pair<Int, String> {
        val c = URL(url).openConnection() as HttpURLConnection
        return try {
            c.requestMethod = method
            c.connectTimeout = 10_000
            c.readTimeout = readTimeout
            c.useCaches = false
            c.instanceFollowRedirects = false
            if (body != null) {
                c.doOutput = true
                c.setRequestProperty("Content-Type", "application/json")
                c.setFixedLengthStreamingMode(body.size)
                c.outputStream.use { it.write(body) }
            }
            val st = c.responseCode
            val s = (if (st >= 400) c.errorStream else c.inputStream)
            st to (s?.use { readCapped(it, 1 shl 20) } ?: "")
        } catch (e: Exception) {
            say("LOG", "http fail " + e.javaClass.simpleName + " " + e.message)
            0 to ""
        } finally {
            c.disconnect()
        }
    }

    private fun readCapped(s: InputStream, max: Int): String {
        val o = java.io.ByteArrayOutputStream()
        val buf = ByteArray(8192)
        while (o.size() < max) {
            val n = s.read(buf, 0, minOf(buf.size, max - o.size()))
            if (n < 0) break
            o.write(buf, 0, n)
        }
        return String(o.toByteArray(), Charsets.UTF_8)
    }

    private fun fail(e: String) = say("PAIR", "fail", e)

    // ---- как HostLink.pair (без Settings/Build/Agent/JSONObject) ----
    fun pair(a0: String, code: String) {
        if (!ADDR.matches(a0)) return fail("addr")
        if (!Regex("""\d{6}""").matches(code)) return fail("code")
        val a = HostCrypto.newPrivate(rnd)
        val ua = HostCrypto.pub(a)
        val begin = """{"dev_id":"$devId","name":"Kotlin E2E","model":"JVM","app":"e2e","A":"$ua"}"""
        val (st, text) = http("POST", "http://$a0/pair/begin", begin.toByteArray(), 10_000)
        if (st == 0) return fail("net")
        if (st == 403) return fail("off")
        if (st == 429 || st == 409) return fail("limit")
        if (st != 200) return fail("proto")
        val pairId = field(text, "pair_id")
        val nh = field(text, "nh")
        val ub = field(text, "B")
        val hid = field(text, "host_id")
        if (!Regex("[0-9a-f]{1,64}").matches(pairId) || !Regex("[0-9a-f]{1,64}").matches(nh) ||
            !Regex("[0-9a-f]{1,520}").matches(ub) || !Regex("[0-9A-Za-z_-]{1,64}").matches(hid)
        ) return fail("proto")
        val b = BigInteger(ub, 16)
        if (!HostCrypto.peerOk(b)) return fail("proto")
        val t = HostCrypto.transcript(pairId, nh, ua, ub)
        val s = HostCrypto.shared(b, a)
        val mk = HostCrypto.mk(s, code, t)
        say("SAS", HostCrypto.sas(mk, t)) // как fire("pairSas")
        val fin = """{"pair_id":"$pairId","proof":"${HostCrypto.proof(mk, t)}"}"""
        val (st2, text2) = http("POST", "http://$a0/pair/finish", fin.toByteArray(), 95_000)
        if (st2 == 0) return fail("net")
        if (st2 == 403) return fail(if (text2.contains("pairing off")) "off" else "bad_code")
        if (st2 == 429) return fail("limit")
        if (st2 != 200) return fail("proto")
        when (field(text2, "status")) {
            "denied" -> return fail("denied")
            "timeout" -> return fail("timeout")
            "ok" -> {}
            else -> return fail("proto")
        }
        if (field(text2, "host_id") != hid) return fail("tag")
        val k = HostCrypto.openKey(mk, t, field(text2, "ct"), field(text2, "tag"), hid) ?: return fail("tag")
        addr = a0
        hostId = hid
        key = k
        authedUntil = 0
        val perms = Regex("\"perms\":\\s*\\[(.*?)\\]").find(text2)?.groupValues?.get(1)?.replace("\"", "") ?: ""
        say("PAIR", "ok", hid, k, perms)
    }

    private fun isRevoked(t: String) = t.trim().let { it.startsWith("revoked") || it.startsWith("unknown device") }

    // как HostLink.denied: привязка удаляется
    private fun denied(st: Int, text: String): Boolean {
        if (st != 403 || !isRevoked(text)) return false
        key = ""
        hostId = ""
        say("REVOKED")
        return true
    }

    // как HostLink.askInfo: /host/info?c=<16 байт hex> -> x обязан сойтись
    private fun askInfo(): Triple<Int, String, Boolean> {
        val c = HostCrypto.hex(ByteArray(16).also { rnd.nextBytes(it) })
        val (st, text) = http("GET", "http://$addr/host/info?" + HostCrypto.query(signed("/host/info", mapOf("c" to c))), null, 10_000)
        val ok = st == 200 && HostCrypto.xOk(key, "host", c, addr, field(text, "x").ifEmpty { null })
        authedUntil = if (ok) System.nanoTime() / 1_000_000 + 60_000 else 0
        return Triple(st, text, ok)
    }

    // как HostLink.verifyHost: null - ПК подтверждён
    private fun verifyHost(): String? {
        if (key.isEmpty() || addr.isEmpty()) return "none"
        if (System.nanoTime() / 1_000_000 < authedUntil) return null
        verifyCalls++
        val (st, text, ok) = askInfo()
        if (denied(st, text)) return "revoked"
        if (st == 0) return "net"
        if (st != 200) return text.trim().ifEmpty { "http $st" }
        return if (ok) null else "unverified"
    }

    fun info() {
        if (key.isEmpty()) return say("INFO", 0, false, "none")
        val (st, text, ok) = askInfo()
        denied(st, text)
        say("INFO", st, ok, text)
    }

    // ---- как HostLink.request ----
    fun req(method: String, path: String, bodyStr: String?) {
        if (key.isEmpty()) return say("RES", 0, "none")
        if (!(path.startsWith("/ctl/") || path.startsWith("/files/"))) return say("RES", 0, "bad path")
        verifyHost()?.let { return say("RES", 0, it) }
        val bytes = bodyStr?.toByteArray(Charsets.UTF_8)
        val p = if (bytes != null) mapOf("bh" to HostCrypto.hex(HostCrypto.sha256(bytes))) else emptyMap()
        val url = "http://$addr$path?" + HostCrypto.query(signed(path, p))
        send(method, url, bytes)
    }

    private fun send(method: String, url: String, bytes: ByteArray?) {
        lastUrl = url
        lastMethod = method
        lastBody = bytes
        val (st, text) = http(method, url, bytes, 10_000)
        denied(st, text)
        say("RES", st, text)
    }

    fun resend() = send(lastMethod, lastUrl, lastBody) // повтор того же подписанного запроса байт-в-байт

    // ---- как Share.upload: verifyHost, HostLink.filesUrl, тело потоком ----
    fun put(name: String, file: String, shaOverride: String?, sizeOverride: Long?) {
        verifyHost()?.let { return say("RES", 0, it) }
        val data = File(file).readBytes()
        val sha = shaOverride ?: HostCrypto.hex(HostCrypto.sha256(data))
        val size = sizeOverride ?: data.size.toLong()
        val url = "http://$addr/files/put?" + HostCrypto.query(signed("/files/put", mapOf("name" to name, "size" to "$size", "sha" to sha)))
        lastUrl = url
        lastMethod = "POST"
        lastBody = data
        val c = URL(url).openConnection() as HttpURLConnection
        try {
            c.requestMethod = "POST"
            c.connectTimeout = 10_000
            c.readTimeout = 60_000
            c.doOutput = true
            c.useCaches = false
            c.instanceFollowRedirects = false
            c.setFixedLengthStreamingMode(data.size.toLong())
            c.outputStream.use { it.write(data) }
            val st = c.responseCode
            val text = (if (st >= 400) c.errorStream else c.inputStream)?.use { readCapped(it, 4096) } ?: ""
            denied(st, text)
            say("RES", st, text)
        } catch (e: Exception) {
            say("RES", 0, "put fail " + e.javaClass.simpleName)
        } finally {
            c.disconnect()
        }
    }

    // ---- как HostLink.streamUrl: verifyHost + подписанный URL; плеер (libmpv) заменён HttpURLConnection ----
    fun stream() {
        verifyHost()?.let { return say("RES", 0, it) }
        val url = "http://$addr/stream?" + HostCrypto.query(signed("/stream", emptyMap()))
        lastUrl = url
        lastMethod = "GET"
        lastBody = null
        val c = URL(url).openConnection() as HttpURLConnection
        c.connectTimeout = 10_000
        c.readTimeout = 60_000
        c.useCaches = false
        c.instanceFollowRedirects = false
        streamBytes.set(0)
        try {
            val st = c.responseCode
            if (st >= 400) {
                val text = c.errorStream?.use { readCapped(it, 4096) } ?: ""
                denied(st, text)
                say("RES", st, text)
                c.disconnect()
                return
            }
            say("RES", st, c.contentType)
            Thread {
                try {
                    val ins = c.inputStream
                    val buf = ByteArray(65536)
                    while (true) {
                        val n = ins.read(buf)
                        if (n < 0) break
                        streamBytes.addAndGet(n.toLong())
                    }
                } catch (_: Exception) {
                }
                say("STREAM", "closed", streamBytes.get())
            }.apply { isDaemon = true }.start()
        } catch (e: Exception) {
            say("RES", 0, "stream fail " + e.javaClass.simpleName)
        }
    }

    // ---- как HostLink.verified + inbound (запросы Host -> доска): query -> (код, тело) ----
    fun inbound(path: String, query: String, local: String) {
        val params = query.split("&").filter { it.isNotEmpty() }.associate {
            URLDecoder.decode(it.substringBefore("="), "UTF-8") to URLDecoder.decode(it.substringAfter("=", ""), "UTF-8")
        }
        if (params["a"] != local) return say("RES", 403, "bad addr") // проверка ДО траты номера n
        val n = params["n"]?.toLongOrNull()
        val sig = Sign.hmac(key, Sign.canon(path, params))
        if (params["h"] != hostId || n == null || !MessageDigest.isEqual(sig.toByteArray(), (params["s"] ?: "").lowercase().toByteArray()) || !guard.accept(n))
            return say("RES", 403, "bad sig")
        when (path) {
            "/h/hello" -> {
                val c = params["c"] ?: ""
                if (!Regex("[0-9a-f]{32}").matches(c)) say("RES", 400, "bad c") else say("RES", 200, """{"x":"${HostCrypto.proveX(key, "board", c, local)}"}""") // JSON, как HostLink.inbound
            }
            "/h/cast" -> say("RES", 200, "ok")
            else -> say("RES", 404, "not found")
        }
    }
}

fun main() {
    val reader = System.`in`.bufferedReader(Charsets.UTF_8)
    while (true) {
        val line = reader.readLine() ?: break
        val f = line.split("\t")
        try {
            when (f[0]) {
                "pair" -> E2E.pair(f[1], f[2])
                "info" -> E2E.info()
                "req" -> E2E.req(f[1], f[2], f.getOrNull(3)?.takeIf { it != "-" })
                "resend" -> E2E.resend()
                "stream" -> E2E.stream()
                "streamstat" -> E2E.say("RES", 200, "bytes=" + E2E.streamBytes.get())
                "put" -> E2E.put(f[1], f[2], f.getOrNull(3)?.takeIf { it != "-" }, f.getOrNull(4)?.takeIf { it != "-" }?.toLong())
                "inbound" -> E2E.inbound(f[1], f[2], f[3])
                "fakea" -> { E2E.fakeA = f[1].takeIf { it != "-" }; E2E.say("OK") }
                "setaddr" -> { E2E.addr = f[1]; E2E.say("OK") }
                "setkey" -> { E2E.key = f[1]; E2E.say("OK") }
                "verifycalls" -> E2E.say("OK", E2E.verifyCalls)
                "errcode" -> E2E.say("OK", ShareLogic.errorCode(f[1].toInt(), f[2]))
                "safename" -> E2E.say("OK", HostCrypto.safeName(f[1]))
                "quit" -> return
                else -> E2E.say("ERR", "unknown " + f[0])
            }
        } catch (e: Exception) {
            E2E.say("ERR", e.javaClass.simpleName, e.message)
        }
    }
}
