package com.example.board_viewer

import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import io.flutter.embedding.android.FlutterActivity
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.plugin.common.MethodChannel
import kotlin.concurrent.thread

class MainActivity : FlutterActivity() {
    private var pickTo: String? = null // ПК, которому уйдут файлы из открытого сейчас системного окна выбора

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        HostAgent.start(this) // HostLink.init, привязка к Wi-Fi, приём запросов ПК (/h/*)
    }

    override fun configureFlutterEngine(engine: FlutterEngine) {
        super.configureFlutterEngine(engine)
        HostAgent.start(this)
        hostChannel(engine)
    }

    // Привязки к ПК (lib/host.dart): всё, что касается ключей, подписи и сопряжения, живёт в HostLink; Dart получает только результаты.
    private fun hostChannel(engine: FlutterEngine) {
        val ch = MethodChannel(engine.dartExecutor.binaryMessenger, "caspian/host")
        val ui = Handler(Looper.getMainLooper())
        // сеть - не в главном потоке; ответ в канал - в главном
        fun bg(res: MethodChannel.Result, f: () -> Any?) = thread(isDaemon = true, name = "host-link") {
            val r = try {
                f()
            } catch (e: Exception) {
                mapOf("error" to "internal")
            }
            ui.post { res.success(r) }
        }
        ch.setMethodCallHandler { call, res ->
            val id = call.argument<String>("host_id") ?: ""
            when (call.method) {
                // Dart повесил обработчик событий (castRequested, stopRequested, revoked, fileReceived): отдаём накопленные
                "ready" -> {
                    HostLink.ready { m, a -> ui.post { ch.invokeMethod(m, a) } }
                    res.success(null)
                }
                "hosts" -> res.success(HostLink.list().map { HostLink.toMap(it) })
                "pair" -> bg(res) { HostLink.pair(call.argument<String>("addr") ?: "", call.argument<String>("code") ?: "") }
                "cancelPair" -> {
                    HostLink.cancelPair()
                    res.success(null)
                }
                "remove" -> {
                    HostLink.remove(id)
                    res.success(null)
                }
                "streamUrl" -> bg(res) { HostLink.streamUrl(id) }
                "info" -> bg(res) { HostLink.info(id) }
                "request" -> bg(res) {
                    @Suppress("UNCHECKED_CAST")
                    val p = (call.argument<Map<String, Any?>>("params") ?: emptyMap()).mapValues { "${it.value}" }
                    HostLink.request(id, call.argument<String>("method") ?: "GET", call.argument<String>("path") ?: "", p, call.argument<String>("body"))
                }
                "setAddr" -> res.success(HostLink.setAddr(id, call.argument<String>("addr") ?: ""))
                // раздел «Файлы»: выбор файлов в системном окне -> очередь отправки на ПК (Share)
                "pickFiles" -> {
                    if (pickTo != null) return@setMethodCallHandler res.success(false)
                    pickTo = id
                    try {
                        startActivityForResult(
                            Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
                                .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true).addFlags(Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION),
                            2,
                        )
                        res.success(true)
                    } catch (_: Exception) {
                        pickTo = null // на доске нет системного выбора файлов
                        res.success(false)
                    }
                }
                "shareList" -> res.success(Share.list())
                "shareCancel" -> {
                    Share.cancel(call.argument<String>("id") ?: "")
                    res.success(null)
                }
                "shareRetry" -> res.success(Share.retry(call.argument<String>("id") ?: ""))
                "shareDelete" -> {
                    Share.delete(call.argument<String>("id") ?: "")
                    res.success(null)
                }
                "shareClear" -> {
                    Share.clear()
                    res.success(null)
                }
                "shareOpen" -> res.success(Share.open(call.argument<String>("id") ?: ""))
                "shareThrottle" -> {
                    Share.throttled = call.argument<Boolean>("on") == true
                    res.success(null)
                }
                else -> res.notImplemented()
            }
        }
    }

    override fun cleanUpFlutterEngine(engine: FlutterEngine) {
        HostLink.detach()
        super.cleanUpFlutterEngine(engine)
    }

    @Deprecated("startActivityForResult")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == 2) { // выбор файлов для «Файлы»
            val to = pickTo
            pickTo = null
            if (to != null && resultCode == RESULT_OK && data != null) {
                val uris = ArrayList<Uri>()
                data.clipData?.let { c -> for (i in 0 until c.itemCount) uris.add(c.getItemAt(i).uri) }
                data.data?.let { if (uris.isEmpty()) uris.add(it) }
                thread(isDaemon = true, name = "share-pick") { Share.enqueue(to, uris) }
            }
        }
    }
}
