package com.example.board_viewer

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.media.projection.MediaProjectionManager
import android.os.Build
import android.os.Bundle
import android.os.SystemClock
import android.provider.Settings
import android.net.Uri
import android.os.Handler
import android.os.Looper
import io.flutter.embedding.android.FlutterActivity
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.plugin.common.MethodChannel
import kotlin.concurrent.thread

class MainActivity : FlutterActivity() {
    companion object {
        /** Снимок экрана на Android до 11 - только записью экрана: открыть приложение с вопросом «Начать запись». */
        fun requestCapture(ctx: Context) {
            if (CaptureService.running || SystemClock.uptimeMillis() - CaptureService.consentAsked < 20_000) return
            try {
                ctx.startActivity(Intent(ctx, MainActivity::class.java)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_REORDER_TO_FRONT)
                    .putExtra("capture", true))
            } catch (_: Exception) {
            }
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        HostAgent.start(this) // HostLink.init, привязка к Wi-Fi, приём запросов ПК (/h/*)
        if (intent?.getBooleanExtra("capture", false) == true) askCapture()
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        if (intent.getBooleanExtra("capture", false)) askCapture()
    }

    private fun askCapture() {
        if (CaptureService.running) return
        // вопрос «Начать запись» подтверждает служба управления (ControlService), если она включена, иначе - человек у доски
        CaptureService.consentAsked = SystemClock.uptimeMillis()
        @Suppress("DEPRECATION")
        startActivityForResult(getSystemService(MediaProjectionManager::class.java).createScreenCaptureIntent(), 1)
    }

    @Deprecated("startActivityForResult")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == 2) return keyPicked(resultCode, data)
        if (requestCode != 1) return
        CaptureService.consentAsked = 0L
        if (resultCode != RESULT_OK || data == null) return
        val svc = Intent(this, CaptureService::class.java).putExtra("data", data)
        if (Build.VERSION.SDK_INT >= 26) startForegroundService(svc) else startService(svc)
    }

    override fun configureFlutterEngine(engine: FlutterEngine) {
        super.configureFlutterEngine(engine)
        HostAgent.start(this)
        hostChannel(engine)
        videoChannel(engine)
        setupChannel(engine)
    }

    // Окно «Настройка доски» (lib/setup.dart): что из разрешений уже включено и переход прямо в нужный экран настроек
    private fun setupChannel(engine: FlutterEngine) {
        val ch = MethodChannel(engine.dartExecutor.binaryMessenger, "caspian/setup")
        val service = ComponentName(this, ControlService::class.java)
        ch.setMethodCallHandler { call, res ->
            when (call.method) {
                "status" -> {
                    // служба после включения подключается не сразу: смотрим и сам список включённых служб
                    val enabled = (Settings.Secure.getString(contentResolver, Settings.Secure.ENABLED_ACCESSIBILITY_SERVICES) ?: "")
                        .split(':').any { ComponentName.unflattenFromString(it) == service }
                    res.success(mapOf(
                        "control" to (ControlService.instance != null || enabled),
                        "install" to (Build.VERSION.SDK_INT < 26 || packageManager.canRequestPackageInstalls()),
                        "sdk" to Build.VERSION.SDK_INT,
                    ))
                }
                "open" -> {
                    val ok = when (call.argument<String>("what")) {
                        // сразу страница самой службы (Android 11+ многие прошивки её открывают), иначе общий список
                        "control" -> tryOpen(Intent("android.settings.ACCESSIBILITY_DETAILS_SETTINGS")
                            .putExtra(Intent.EXTRA_COMPONENT_NAME, service.flattenToString())
                            .putExtra(":settings:fragment_args_key", service.flattenToString()))
                            || tryOpen(Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS)
                                .putExtra(":settings:fragment_args_key", service.flattenToString()))
                        // Android 13+: переключатель службы серый («Ограниченная настройка») - разрешают в сведениях о приложении, меню ⋮
                        "appinfo" -> tryOpen(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:$packageName")))
                        "install" -> Build.VERSION.SDK_INT >= 26 &&
                            tryOpen(Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:$packageName")))
                        else -> false
                    }
                    res.success(ok)
                }
                // ключ администратора (Adopt.kt): открытый ключ Veyon, по нему ПК администратора привязывает доску сам
                "keys" -> {
                    Adopt.init(this)
                    res.success(Adopt.keys())
                }
                "removeKey" -> {
                    Adopt.init(this)
                    Adopt.removeKey(call.argument<String>("fp") ?: "")
                    res.success(true)
                }
                "pickKey" -> {
                    // системный выбор файла (флешка, «Загрузки»); ответ - код ошибки или null, когда ключ добавлен
                    if (keyResult != null) return@setMethodCallHandler res.success("busy")
                    keyResult = res
                    try {
                        @Suppress("DEPRECATION")
                        startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), 2)
                    } catch (_: Exception) {
                        keyResult = null
                        res.success("picker")
                    }
                }
                else -> res.notImplemented()
            }
        }
    }

    private var keyResult: MethodChannel.Result? = null

    // выбранный файл ключа: читаем не больше 16 КБ, имя ключа - папка Veyon неизвестна, берём имя файла
    private fun keyPicked(resultCode: Int, data: Intent?) {
        val res = keyResult ?: return
        keyResult = null
        val uri = data?.data
        if (resultCode != RESULT_OK || uri == null) return res.success("cancel")
        thread {
            val answer = try {
                val text = contentResolver.openInputStream(uri)?.use { HostLink.readCapped(it, 16384) } ?: ""
                var name = "Veyon"
                contentResolver.query(uri, arrayOf(android.provider.OpenableColumns.DISPLAY_NAME), null, null, null)?.use {
                    if (it.moveToFirst()) name = it.getString(0)?.substringBeforeLast('.')?.takeIf { n -> n.isNotBlank() && n != "key" } ?: name
                }
                Adopt.init(this)
                Adopt.addKey(text, name)
            } catch (_: Exception) {
                "read"
            }
            runOnUiThread { res.success(answer) }
        }
    }

    // нет такого экрана или прошивка его не даёт (SecurityException) - false, тогда пробуем следующий
    private fun tryOpen(i: Intent): Boolean = try {
        startActivity(i)
        true
    } catch (_: Exception) {
        false
    }

    private var video: NativeVideo? = null

    // Приёмник кадров /stream2 (NativeVideo): текстура для виджета Texture, события - обратно в Dart
    private fun videoChannel(engine: FlutterEngine) {
        val ch = MethodChannel(engine.dartExecutor.binaryMessenger, "caspian/video")
        val ui = Handler(Looper.getMainLooper())
        ch.setMethodCallHandler { call, res ->
            when (call.method) {
                "create" -> {
                    val v = video ?: NativeVideo(engine.renderer, this) { e -> ui.post { ch.invokeMethod("event", e) } }.also { video = it }
                    res.success(v.textureId)
                }
                "open" -> {
                    video?.open(call.argument<String>("url") ?: "")
                    res.success(null)
                }
                "stop" -> {
                    video?.stop()
                    res.success(null)
                }
                else -> res.notImplemented()
            }
        }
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
                // Dart повесил обработчик событий (castRequested, stopRequested, revoked): отдаём накопленные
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
                else -> res.notImplemented()
            }
        }
    }

    override fun cleanUpFlutterEngine(engine: FlutterEngine) {
        video?.dispose()
        video = null
        HostLink.detach()
        super.cleanUpFlutterEngine(engine)
    }
}
