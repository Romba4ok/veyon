package com.example.board_viewer

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.net.Uri
import android.os.Build
import android.util.Log
import java.io.BufferedInputStream
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.io.OutputStream
import java.net.ServerSocket
import java.net.Socket
import kotlin.concurrent.thread

// Приём запросов ПК (Host), привязанных к этой доске: «Транслировать на доску» и остановка показа (/h/*, подпись ключом Host'а).
// Команд управления доской (экран, яркость, приложения, ключ админа) здесь нет: версия «демонстрация».
// Заодно запускает HostLink (без него не работают сопряжение и показ) и привязывает процесс к Wi-Fi/Ethernet без интернета.
object HostAgent {
    const val PORT = 8790
    private var started = false
    private lateinit var app: Context

    @Synchronized
    fun start(ctx: Context) {
        if (started) return
        started = true
        app = ctx.applicationContext
        HostLink.init(app)
        bindLocal()
        thread(isDaemon = true, name = "host-http") { serve() }
    }

    // Трансляция работает только по локальной сети, интернет им не нужен. Но если у Wi-Fi нет интернета,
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
            Log.w("HostAgent", "не удалось следить за сетью", e)
        }
    }

    private fun serve() {
        val ss = try {
            ServerSocket(PORT)
        } catch (e: IOException) {
            Log.e("HostAgent", "порт $PORT занят", e)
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
    private const val MAX_BODY = 8192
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
                var heads = 0
                var length = 0
                while (true) {
                    val h = readLine(inp, deadline)
                    if (h.isNullOrEmpty()) break
                    if (++heads > MAX_HEADERS) throw IOException("слишком много заголовков")
                    if (h.startsWith("content-length:", ignoreCase = true)) length = h.substringAfter(':').trim().toIntOrNull() ?: 0
                }
                val uri = Uri.parse("http://x" + (line.split(" ").getOrNull(1) ?: "/"))
                val out = c.getOutputStream()
                val path = uri.path ?: "/"
                val params = uri.queryParameterNames.associateWith { uri.getQueryParameter(it) ?: "" }
                val ip = c.inetAddress?.hostAddress ?: ""
                val local = "${c.localAddress?.hostAddress}:${c.localPort}"
                // привязка по ключу Veyon (Adopt.kt): без подписи K - её ещё нет; подлинность ПК проверяет подпись RSA
                if (path == "/h/adopt/begin") {
                    val (code, msg) = HostLink.adoptBegin()
                    reply(out, code, if (code == 200) "application/json" else "text/plain", msg)
                    return
                }
                if (path == "/h/adopt") {
                    if (length !in 1..MAX_BODY) return reply(out, 400, "text/plain", "bad body")
                    val body = ByteArray(length)
                    var got = 0
                    while (got < length) {
                        val n = inp.read(body, got, length - got)
                        if (n < 0) break
                        got += n
                    }
                    val (code, msg) = HostLink.adoptFinish(String(body, 0, got, Charsets.UTF_8), ip, local)
                    reply(out, code, if (code == 200) "application/json" else "text/plain", msg)
                    return
                }
                if (path.startsWith("/h/")) { // запросы ПК (Host), привязанных к этой доске: подпись ключом Host'а
                    val (code, msg) = HostLink.inbound(path, params, c.inetAddress?.hostAddress ?: "", "${c.localAddress?.hostAddress}:${c.localPort}")
                    if (msg is ByteArray) reply(out, code, "image/jpeg", msg) // /h/shot: снимок экрана доски
                    else reply(out, code, "text/plain", msg.toString())
                    return
                }
                reply(out, 404, "text/plain", "not found")
            }
        } catch (e: Exception) {
            Log.w("HostAgent", "запрос оборвался", e)
        }
    }

    // Строка запроса или заголовка: читаем по байту, с пределом по длине и времени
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

    private fun reply(out: OutputStream, code: Int, type: String, body: String) =
        reply(out, code, type, body.toByteArray())

    private fun reply(out: OutputStream, code: Int, type: String, body: ByteArray) {
        out.write("HTTP/1.0 $code X\r\nContent-Type: $type; charset=utf-8\r\nContent-Length: ${body.size}\r\nConnection: close\r\n\r\n".toByteArray())
        out.write(body)
        out.flush()
    }
}
