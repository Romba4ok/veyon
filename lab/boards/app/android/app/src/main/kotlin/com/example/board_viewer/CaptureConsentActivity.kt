package com.example.board_viewer

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.media.projection.MediaProjectionManager
import android.os.Build
import android.os.Bundle
import android.os.SystemClock
import android.util.Log

// Прозрачное окно только для системного вопроса «Начать запись экрана?»: запись нужна окну «Экран доски» на ПК
// (около 10 кадров/с вместо ~3 у снимков спец. возможностей). Само приложение доски на передний план не выходит:
// окно закрывается сразу после ответа, под ним остаётся то, что было открыто. Кнопку «Начать» нажимает ControlService.
class CaptureConsentActivity : Activity() {
    companion object {
        /** Попросить запись экрана; не чаще раза в 30 с (если вопрос закрыли «Отмена», доска не дёргается на каждый кадр). */
        fun request(ctx: Context) {
            val now = SystemClock.uptimeMillis()
            if (CaptureService.running || now - asked < 30_000) return
            asked = now
            try {
                // от службы спец. возможностей: Android разрешает ей открывать окна из фона
                val from: Context = ControlService.instance ?: ctx
                from.startActivity(Intent(from, CaptureConsentActivity::class.java)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_NO_ANIMATION))
            } catch (e: Exception) {
                Log.w("CaptureConsent", "окно вопроса не открылось", e)
            }
        }

        @Volatile
        private var asked = 0L
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        CaptureService.consentAsked = SystemClock.uptimeMillis()
        @Suppress("DEPRECATION")
        startActivityForResult(getSystemService(MediaProjectionManager::class.java).createScreenCaptureIntent(), 1)
    }

    @Deprecated("startActivityForResult")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        CaptureService.consentAsked = 0L
        if (resultCode == RESULT_OK && data != null) {
            val svc = Intent(this, CaptureService::class.java).putExtra("data", data)
            if (Build.VERSION.SDK_INT >= 26) startForegroundService(svc) else startService(svc)
        }
        finish()
    }
}
