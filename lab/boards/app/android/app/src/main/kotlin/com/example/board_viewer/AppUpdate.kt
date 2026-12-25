package com.example.board_viewer

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.pm.PackageInstaller
import android.net.Uri
import android.os.Build
import android.provider.Settings
import android.util.Log
import java.net.HttpURLConnection
import java.net.URL
import kotlin.concurrent.thread

// Обновление приложения с ПК (команда /h/update от caspian-host): доска сама скачивает APK с ПК, который её привязал,
// и ставит его через PackageInstaller. Подпись APK Android сверяет сам: чужой файл поверх этого приложения не встанет.
// На Android 12+ обновление встаёт без вопросов, если прошлую версию ставило само приложение; иначе система один раз
// покажет окно «Установить». Разрешение «Установка неизвестных приложений» для CaspianScreen нужно включить один раз.
object AppUpdate {
    private const val TAG = "AppUpdate"
    @Volatile private var busy = false
    @Volatile private var busySince = 0L // окно «Установить» могли закрыть, не ответив: через 3 минуты можно снова

    fun build(ctx: Context): Long {
        val pi = ctx.packageManager.getPackageInfo(ctx.packageName, 0)
        @Suppress("DEPRECATION")
        return if (Build.VERSION.SDK_INT >= 28) pi.longVersionCode else pi.versionCode.toLong()
    }

    fun versionName(ctx: Context): String = ctx.packageManager.getPackageInfo(ctx.packageName, 0).versionName ?: ""

    /// Сборки Flutter --split-per-abi: код версии = abi*1000 + номер (1 - armeabi-v7a, 2 - arm64-v8a, 4 - x86_64).
    /// Ставить надо файл того же abi: иначе код окажется меньше и Android откажет как в «понижении версии».
    fun apkName(ctx: Context): String = when (build(ctx) / 1000) {
        2L -> "CaspianScreen-arm64.apk"
        4L -> "CaspianScreen-x86_64.apk"
        else -> "CaspianScreen.apk"
    }

    /** Начать обновление с http://ip:port/update/<файл>. Ответ - код и текст для ПК; сама установка идёт в фоне. */
    fun start(ctx: Context, ip: String, port: Int, offered: Long): Pair<Int, String> {
        if (offered in 1..(build(ctx) % 1000)) return 200 to "current"
        if (Build.VERSION.SDK_INT >= 26 && !ctx.packageManager.canRequestPackageInstalls()) {
            try { // открываем нужный переключатель: его включают один раз руками
                ctx.startActivity(
                    Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:${ctx.packageName}"))
                        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                )
            } catch (e: Exception) {
                Log.w(TAG, "настройки не открылись", e)
            }
            return 409 to "no install permission"
        }
        if (busy && android.os.SystemClock.elapsedRealtime() - busySince < 180_000) return 200 to "busy"
        busy = true
        busySince = android.os.SystemClock.elapsedRealtime()
        val url = "http://$ip:$port/update/${apkName(ctx)}"
        thread(name = "app-update") {
            try {
                val c = URL(url).openConnection() as HttpURLConnection
                c.connectTimeout = 5000
                c.readTimeout = 20000
                if (c.responseCode != 200) throw IllegalStateException("ПК ответил ${c.responseCode} на $url")
                val pi = ctx.packageManager.packageInstaller
                val params = PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL)
                params.setAppPackageName(ctx.packageName)
                if (Build.VERSION.SDK_INT >= 31) params.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_NOT_REQUIRED)
                val len = c.contentLengthLong
                if (len > 0) params.setSize(len)
                val id = pi.createSession(params)
                pi.openSession(id).use { s ->
                    s.openWrite("app.apk", 0, len).use { out ->
                        c.inputStream.use { it.copyTo(out, 64 * 1024) }
                        s.fsync(out)
                    }
                    val flags = PendingIntent.FLAG_UPDATE_CURRENT or (if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0)
                    val done = PendingIntent.getBroadcast(ctx, 0, Intent(ctx, UpdateReceiver::class.java), flags)
                    s.commit(done.intentSender)
                }
                Log.i(TAG, "обновление скачано ($len байт), ставится")
            } catch (e: Exception) {
                busy = false
                Log.w(TAG, "обновление не скачалось", e)
            }
        }
        return 200 to "started"
    }

    internal fun finished() {
        busy = false
    }
}

// Итог установки. Если системе нужно согласие - открываем её окно «Установить» (приложение в это время на экране доски).
class UpdateReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        when (intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE)) {
            PackageInstaller.STATUS_PENDING_USER_ACTION -> {
                @Suppress("DEPRECATION")
                val confirm = intent.getParcelableExtra<Intent>(Intent.EXTRA_INTENT) ?: return
                ControlService.installAsked = android.os.SystemClock.uptimeMillis() // «Установить» нажмёт служба управления, если включена
                try {
                    context.startActivity(confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
                } catch (e: Exception) {
                    AppUpdate.finished()
                    Log.w("UpdateReceiver", "окно установки не открылось", e)
                }
            }
            PackageInstaller.STATUS_SUCCESS -> AppUpdate.finished() // процесс сейчас перезапустится с новой версией
            else -> {
                AppUpdate.finished()
                Log.w("UpdateReceiver", "обновление не установилось: ${intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE)}")
            }
        }
    }
}
