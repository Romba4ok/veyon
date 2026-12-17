package com.example.board_viewer

import android.content.Context
import android.content.Intent
import android.media.AudioManager
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.net.Uri
import android.os.Build
import android.os.PowerManager
import android.os.SystemClock
import android.provider.Settings
import android.util.Log
import java.io.BufferedInputStream
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.io.OutputStream
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.NetworkInterface
import java.net.ServerSocket
import java.net.Socket
import java.security.MessageDigest
import java.security.SecureRandom
import kotlin.concurrent.thread
import org.json.JSONArray
import org.json.JSONObject

// Агент для консоли админа (pc/admin.py): HTTP-команды на PORT, объявление о себе по UDP раз в 3 с.
object Agent {
    const val PORT = 8790
    private const val ANNOUNCE_PORT = 41235 // тот же номер в pc/admin.py
    private var started = false
    private lateinit var app: Context

    @Synchronized
    fun start(ctx: Context) {
        if (started) return
        started = true
        app = ctx.applicationContext
        HostLink.init(app)
        bindLocal()
        thread(isDaemon = true, name = "agent-http") { serve() }
        thread(isDaemon = true, name = "agent-udp") { announce() }
    }

    // Трансляция и управление работают только по локальной сети, интернет им не нужен. Но если у Wi-Fi нет интернета,
    // а мобильные данные включены, Android по умолчанию шлёт трафик приложения в мобильную сеть, и ПК становится
    // недоступен. Поэтому, пока есть Wi-Fi или Ethernet, весь процесс (Dart, плеер, этот агент) привязан к нему.
    // shortcut: если подключены сразу Wi-Fi и Ethernet, берётся тот, что появился последним.
    private fun bindLocal() {
        if (Build.VERSION.SDK_INT < 23) return
        val cm = app.getSystemService(ConnectivityManager::class.java) ?: return
        val req = NetworkRequest.Builder()
            .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
            .addTransportType(NetworkCapabilities.TRANSPORT_ETHERNET)
            .removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
            .build()
        try {
            cm.registerNetworkCallback(req, object : ConnectivityManager.NetworkCallback() {
                override fun onAvailable(n: Network) {
                    cm.bindProcessToNetwork(n)
                }

                override fun onLost(n: Network) {
                    if (cm.boundNetworkForProcess == n) cm.bindProcessToNetwork(null) // дальше - сеть по умолчанию, например раздача
                }
            })
        } catch (e: Exception) {
            Log.w("Agent", "не удалось следить за сетью", e)
        }
    }

    // Ключ прописывает консоль админа: по ADB (SetupReceiver), сопряжением по коду (/pair) или сменой ключа (/rekey)
    fun setKey(k: String) = prefs().edit().putString("key", k).apply()
    fun key() = prefs().getString("key", "") ?: ""
    private fun prefs() = app.getSharedPreferences("agent", 0)

    fun name(): String = Settings.Global.getString(app.contentResolver, "device_name") ?: Build.MODEL

    // постоянный id устройства для консоли: по нему она узнаёт доску после смены IP и хранит её название и группу
    private fun id(): String = (Settings.Secure.getString(app.contentResolver, Settings.Secure.ANDROID_ID) ?: "").take(32)

    private val guard by lazy { Sign.Guard(prefs().getLong("maxn", 0L)) } // самый новый номер переживает перезагрузку

    private fun verified(path: String, params: Map<String, String>): Boolean {
        val k = key()
        val n = params["n"]?.toLongOrNull() ?: return false
        if (k.isEmpty()) return false
        val sig = Sign.hmac(k, Sign.canon(path, params))
        if (!MessageDigest.isEqual(sig.toByteArray(), (params["s"] ?: "").lowercase().toByteArray())) return false
        val before = guard.maxN
        if (!guard.accept(n)) return false
        if (guard.maxN != before) prefs().edit().putLong("maxn", guard.maxN).apply()
        return true
    }

    // ---------- сопряжение без ADB ----------
    // Доска показывает код из 6 цифр, админ вводит его у себя, и консоль присылает ключ по Wi-Fi (/pair).
    // Код виден только на экране доски: подключить её может тот, кто стоит рядом, а не любой ПК в сети.
    private val rnd = SecureRandom()
    private var pairCode: String? = null
    private var pairUntil = 0L
    private var pairFails = 0

    @Volatile
    var pairOk = false // последнее сопряжение удалось: экран настройки показывает «Подключено»

    @Synchronized
    fun startPairing(): String {
        val c = "%06d".format(rnd.nextInt(1_000_000))
        pairCode = c
        pairUntil = SystemClock.elapsedRealtime() + 10 * 60_000L // 10 минут
        pairFails = 0
        pairOk = false
        return c
    }

    @Synchronized
    fun stopPairing() {
        pairCode = null
    }

    @Synchronized
    fun pairing() = pairCode != null && SystemClock.elapsedRealtime() < pairUntil

    @Synchronized
    private fun pair(code: String, k: String): Pair<Int, String> {
        val c = pairCode
        if (c == null || SystemClock.elapsedRealtime() > pairUntil) {
            pairCode = null
            return 403 to "pairing off"
        }
        if (!MessageDigest.isEqual(c.toByteArray(), code.toByteArray())) {
            if (++pairFails >= 5) pairCode = null // перебор: код сгорает, на доске надо показать новый
            return 403 to "bad code"
        }
        if (!Regex("[0-9a-fA-F]{16,128}").matches(k)) return 400 to "bad key format"
        setKey(k)
        pairCode = null
        pairOk = true
        return 200 to "ok"
    }

    private fun announce() {
        val s = DatagramSocket().apply { broadcast = true }
        while (true) {
            // c - экран снимается, a - служба управления включена
            val flags = (if (CaptureService.running) "c" else "") + (if (ControlService.instance != null) "a" else "")
            // имя последним: в нём может быть двоеточие
            val msg = "CSBOARD2:$PORT:$flags:${Build.VERSION.RELEASE}:${id()}:${name()}".toByteArray()
            for (to in targets()) {
                try {
                    s.send(DatagramPacket(msg, msg.size, to, ANNOUNCE_PORT))
                } catch (_: IOException) {
                } // сеть ещё не поднялась или интерфейс пропал
            }
            Thread.sleep(3000)
        }
    }

    // 255.255.255.255 Android отправляет только по маршруту по умолчанию: у телефона, раздающего интернет, это мобильная
    // сеть, и ПК в раздаче объявлений не видит. Поэтому шлём ещё в широковещательный адрес каждой сети устройства.
    // Список собирается заново каждый раз: сеть могла смениться.
    private fun targets(): List<InetAddress> {
        val l = mutableListOf(InetAddress.getByName("255.255.255.255"))
        try {
            for (i in NetworkInterface.getNetworkInterfaces()) {
                if (!i.isUp || i.isLoopback) continue
                for (a in i.interfaceAddresses) a.broadcast?.let { l += it }
            }
        } catch (_: Exception) {
        }
        return l
    }

    private fun serve() {
        val ss = try {
            ServerSocket(PORT)
        } catch (e: IOException) {
            Log.e("Agent", "порт $PORT занят", e)
            return
        }
        while (true) {
            val c = ss.accept()
            val ip = c.inetAddress?.hostAddress ?: ""
            // не больше 4 одновременных соединений с одного IP: один адрес не занимает все потоки
            if (perIp.merge(ip, 1) { a, b -> a + b }!! > MAX_PER_IP) {
                release(ip)
                try { c.close() } catch (_: IOException) {}
                continue
            }
            if (active.incrementAndGet() > MAX_CONN) { // лишние соединения закрываем сразу: сеть доски общая, перебор не должен съесть потоки
                active.decrementAndGet()
                release(ip)
                try { c.close() } catch (_: IOException) {}
                continue
            }
            try {
                pool.execute { try { handle(c) } finally { active.decrementAndGet(); release(ip) } }
            } catch (e: Exception) {
                active.decrementAndGet()
                release(ip)
                try { c.close() } catch (_: IOException) {}
            }
        }
    }

    private const val MAX_CONN = 32
    private const val MAX_PER_IP = 4
    private val perIp = java.util.concurrent.ConcurrentHashMap<String, Int>()
    private fun release(ip: String) { perIp.compute(ip) { _, v -> if (v == null || v <= 1) null else v - 1 } }
    private const val MAX_HEADERS = 64
    private const val MAX_LINE = 8192
    private const val HEAD_MS = 5_000L // всё начало запроса (строка и заголовки) - не дольше: от «капельной» отправки по байту
    private val active = java.util.concurrent.atomic.AtomicInteger()
    private val pool = java.util.concurrent.Executors.newFixedThreadPool(MAX_CONN) { r -> Thread(r, "agent-conn").apply { isDaemon = true } }

    private fun handle(c: Socket) {
        try {
            c.use {
                c.soTimeout = 10000
                val inp = BufferedInputStream(c.getInputStream())
                val deadline = System.nanoTime() + HEAD_MS * 1_000_000
                val line = readLine(inp, deadline) ?: return
                var len = -1L // из заголовков нужен только Content-Length, и то для /h/files/put
                var heads = 0
                while (true) {
                    val h = readLine(inp, deadline)
                    if (h.isNullOrEmpty()) break
                    if (++heads > MAX_HEADERS) throw IOException("слишком много заголовков")
                    if (h.startsWith("content-length:", ignoreCase = true)) len = h.substring(15).trim().toLongOrNull() ?: -1L
                }
                val uri = Uri.parse("http://x" + (line.split(" ").getOrNull(1) ?: "/"))
                val out = c.getOutputStream()
                val path = uri.path ?: "/"
                val params = uri.queryParameterNames.associateWith { uri.getQueryParameter(it) ?: "" }
                if (path == "/pair") { // единственная команда без подписи: она передаёт ключ, но только с верным кодом
                    val (code, msg) = pair(params["code"] ?: "", params["k"] ?: "")
                    reply(out, code, "text/plain", msg)
                    return
                }
                if (path.startsWith("/h/")) { // запросы ПК (Host), привязанных к этой доске: подпись ключом Host'а, не админским
                    val (code, msg) = HostLink.inbound(line.substringBefore(' '), path, params, inp, len, c.inetAddress?.hostAddress ?: "", "${c.localAddress?.hostAddress}:${c.localPort}")
                    reply(out, code, "text/plain", msg)
                    return
                }
                if (!verified(path, params)) {
                    reply(out, 403, "text/plain", "bad key") // нет ключа, чужой ключ, повтор или устаревший запрос
                    return
                }
                when (path) {
                    "/shot" -> {
                        val jpg = CaptureService.jpeg(uri.getQueryParameter("w")?.toIntOrNull() ?: 320)
                        if (jpg == null) reply(out, 503, "text/plain", "no capture")
                        else reply(out, 200, "image/jpeg", jpg)
                    }
                    "/cmd" -> {
                        val err = ControlService.run(uri)
                        reply(out, if (err == null) 200 else 500, "text/plain", err ?: "ok")
                    }
                    "/state" -> reply(out, 200, "application/json", state())
                    "/apps" -> reply(out, 200, "application/json", apps())
                    // проверка связи из консоли: kb=0 - задержка, иначе столько килобайт - скорость
                    "/ping" -> reply(out, 200, "application/octet-stream", ByteArray(1024 * (params["kb"]?.toIntOrNull() ?: 0).coerceIn(0, 4096)))
                    "/rekey" -> { // админ сменил ключ: запрос подписан прежним, новый - в параметре
                        val nk = params["nk"] ?: ""
                        if (!Regex("[0-9a-fA-F]{16,128}").matches(nk)) reply(out, 400, "text/plain", "bad key format")
                        else reply(out, 200, "text/plain", "ok").also { setKey(nk) }
                    }
                    else -> reply(out, 404, "text/plain", "not found")
                }
            }
        } catch (e: Exception) {
            Log.w("Agent", "запрос оборвался", e)
        }
    }

    // Строка запроса или заголовка: тело запроса (файл от Host) идёт за ними теми же байтами, поэтому читаем без символьного буфера
    private fun readLine(i: BufferedInputStream, deadline: Long): String? {
        val b = ByteArrayOutputStream()
        while (true) {
            val x = i.read()
            if (x < 0) return if (b.size() == 0) null else b.toString(Charsets.UTF_8.name())
            if (x == 10) return b.toString(Charsets.UTF_8.name()).trimEnd('\r') // 10 - перевод строки
            if (b.size() > MAX_LINE || System.nanoTime() > deadline) throw IOException("слишком длинная или медленная строка")
            b.write(x)
        }
    }

    // Громкость, яркость, экран и что умеет устройство - для окна управления в консоли
    private fun state(): String {
        val am = app.getSystemService(AudioManager::class.java)
        val max = am.getStreamMaxVolume(AudioManager.STREAM_MUSIC).coerceAtLeast(1)
        val bright = try {
            Settings.System.getInt(app.contentResolver, Settings.System.SCREEN_BRIGHTNESS) * 100 / 255
        } catch (_: Exception) {
            -1
        }
        val pm = app.packageManager
        return JSONObject()
            .put("name", name()).put("id", id()).put("android", Build.VERSION.RELEASE)
            .put("app", try { pm.getPackageInfo(app.packageName, 0).versionName } catch (_: Exception) { "" })
            .put("abi", Build.SUPPORTED_ABIS.firstOrNull() ?: "")
            .put("vol", am.getStreamVolume(AudioManager.STREAM_MUSIC) * 100 / max)
            .put("bright", bright)
            .put("canBright", Build.VERSION.SDK_INT < 23 || Settings.System.canWrite(app))
            .put("canInstall", Build.VERSION.SDK_INT < 26 || pm.canRequestPackageInstalls())
            .put("awake", app.getSystemService(PowerManager::class.java).isInteractive)
            .put("control", ControlService.instance != null)
            .put("capture", CaptureService.running)
            .toString()
    }

    // Приложения с иконкой на рабочем столе: их админ может запустить (нужен <queries> LAUNCHER в манифесте)
    private fun apps(): String {
        val pm = app.packageManager
        val list = pm.queryIntentActivities(Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER), 0)
            .map { it.loadLabel(pm).toString() to it.activityInfo.packageName }
            .filter { it.second != app.packageName }
            .distinctBy { it.second }
            .sortedBy { it.first.lowercase() }
        val arr = JSONArray()
        for ((label, pkg) in list.take(300)) arr.put(JSONObject().put("label", label).put("pkg", pkg))
        return arr.toString()
    }

    private fun reply(out: OutputStream, code: Int, type: String, body: String) =
        reply(out, code, type, body.toByteArray())

    private fun reply(out: OutputStream, code: Int, type: String, body: ByteArray) {
        out.write("HTTP/1.0 $code X\r\nContent-Type: $type; charset=utf-8\r\nContent-Length: ${body.size}\r\nConnection: close\r\n\r\n".toByteArray())
        out.write(body)
        out.flush()
    }
}
