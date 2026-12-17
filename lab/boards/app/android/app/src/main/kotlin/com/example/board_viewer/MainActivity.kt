package com.example.board_viewer

import android.content.Intent
import android.media.projection.MediaProjectionManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.provider.Settings
import io.flutter.embedding.android.FlutterActivity
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.plugin.common.MethodChannel
import kotlin.concurrent.thread

class MainActivity : FlutterActivity() {
    companion object {
        // Команда консоли админа «показать экран ПК» (ControlService.cast): ждёт, пока её заберёт Dart (takeCast).
        // Так она не теряется, если приложение ещё только запускается.
        @Volatile
        var pendingCast: Map<String, String>? = null

        @Volatile
        var pendingMsg: Map<String, String>? = null // сообщение админа на весь экран (ControlService.message)
    }

    private var asked = false
    private var pickTo: String? = null // ПК, которому уйдут файлы из открытого сейчас системного окна выбора
    private var channel: MethodChannel? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        Agent.start(this)
        handle(intent)
    }

    // команды консоли админа: показать экран ПК (cast), сообщение на весь экран (msg)
    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        handle(intent)
    }

    private fun handle(i: Intent) {
        if (i.getBooleanExtra("cast", false)) channel?.invokeMethod("castChanged", null) // Dart сам спросит takeCast
        if (i.getBooleanExtra("msg", false)) channel?.invokeMethod("msgChanged", null)
        // ключ по ADB теперь приходит в SetupReceiver: окно открывает кто угодно, и ключ отсюда подменило бы любое приложение
        // без ключа доску не подключали к админу: снимать экран некому, не дёргаем учителя запросом записи
        if (Agent.key().isNotEmpty()) askCapture()
    }

    // Экран «Удалённое управление» (lib/main.dart): состояние шагов настройки и переходы в системные настройки.
    override fun configureFlutterEngine(engine: FlutterEngine) {
        super.configureFlutterEngine(engine)
        hostChannel(engine)
        val ch = MethodChannel(engine.dartExecutor.binaryMessenger, "caspian/setup")
        channel = ch
        ch.setMethodCallHandler { call, res ->
            when (call.method) {
                "takeCast" -> {
                    res.success(pendingCast)
                    pendingCast = null
                }
                "takeMsg" -> {
                    res.success(pendingMsg)
                    pendingMsg = null
                }
                "status" -> res.success(
                    mapOf(
                        "control" to (ControlService.instance != null),
                        "capture" to CaptureService.running,
                        "overlay" to (Build.VERSION.SDK_INT < 23 || Settings.canDrawOverlays(this)),
                        "paired" to Agent.key().isNotEmpty(),
                        "pairing" to Agent.pairing(),
                        "pairOk" to Agent.pairOk,
                        "name" to Agent.name(),
                        "xiaomi" to Build.MANUFACTURER.equals("Xiaomi", ignoreCase = true),
                        "canBright" to (Build.VERSION.SDK_INT < 23 || Settings.System.canWrite(this)),
                        "canInstall" to (Build.VERSION.SDK_INT < 26 || packageManager.canRequestPackageInstalls()),
                    )
                )
                "openAccessibility" -> open(Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS), res)
                "openOverlay" -> open(Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:$packageName")), res)
                // MIUI: свои разрешения «окна из фона» и «экран блокировки» - на отдельном экране «Другие разрешения»
                "openMiuiPerms" -> open(
                    Intent("miui.intent.action.APP_PERM_EDITOR")
                        .setClassName("com.miui.securitycenter", "com.miui.permcenter.permissions.PermissionsEditorActivity")
                        .putExtra("extra_pkgname", packageName),
                    res,
                    fallback = Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:$packageName")),
                )
                "openWriteSettings" -> open(Intent(Settings.ACTION_MANAGE_WRITE_SETTINGS, Uri.parse("package:$packageName")), res)
                "openInstallSources" -> open(Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:$packageName")), res)
                "openAppInfo" -> open(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:$packageName")), res)
                "startCapture" -> {
                    askCapture()
                    res.success(null)
                }
                "startPairing" -> res.success(Agent.startPairing())
                "stopPairing" -> {
                    Agent.stopPairing()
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

    private fun open(i: Intent, res: MethodChannel.Result, fallback: Intent = Intent(Settings.ACTION_SETTINGS)) {
        try {
            startActivity(i)
        } catch (_: Exception) {
            try {
                startActivity(fallback) // у прошивки нет этого экрана: ближайший подходящий
            } catch (_: Exception) {
                startActivity(Intent(Settings.ACTION_SETTINGS))
            }
        }
        res.success(null)
    }

    private fun askCapture() {
        if (CaptureService.running || asked) return
        asked = true
        // после appops PROJECT_MEDIA allow (настройка по ADB) система не спрашивает; иначе вопрос «Начать» подтверждает
        // служба управления (ControlService), если она включена, а без неё - человек у доски
        CaptureService.consentAsked = SystemClock.uptimeMillis()
        @Suppress("DEPRECATION")
        startActivityForResult(getSystemService(MediaProjectionManager::class.java).createScreenCaptureIntent(), 1)
    }

    @Deprecated("startActivityForResult")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == 2) {
            val to = pickTo
            pickTo = null
            if (to != null && resultCode == RESULT_OK && data != null) {
                val uris = ArrayList<Uri>()
                data.clipData?.let { c -> for (i in 0 until c.itemCount) uris.add(c.getItemAt(i).uri) }
                data.data?.let { if (uris.isEmpty()) uris.add(it) }
                thread(isDaemon = true, name = "share-pick") { Share.enqueue(to, uris) }
            }
            return
        }
        if (requestCode != 1) return
        asked = false
        CaptureService.consentAsked = 0L
        if (resultCode != RESULT_OK || data == null) return
        val svc = Intent(this, CaptureService::class.java).putExtra("data", data)
        if (Build.VERSION.SDK_INT >= 26) startForegroundService(svc) else startService(svc)
    }
}
