package com.example.board_viewer

import android.app.Activity
import android.app.KeyguardManager
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.WindowManager

// Будит экран по команде консоли админа: прозрачное окно с «включить экран» и «поверх блокировки» и сразу закрывается,
// под ним остаётся то, что было на экране. Блокировку без пароля снимает; PIN админ вводит касаниями.
// WakeLock с ACQUIRE_CAUSES_WAKEUP на Android 14+ требует отдельного разрешения, окно - нет.
class WakeActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        if (Build.VERSION.SDK_INT >= 27) {
            setShowWhenLocked(true)
            setTurnScreenOn(true)
        } else {
            @Suppress("DEPRECATION")
            window.addFlags(WindowManager.LayoutParams.FLAG_SHOW_WHEN_LOCKED or WindowManager.LayoutParams.FLAG_TURN_SCREEN_ON)
        }
        if (Build.VERSION.SDK_INT >= 26) getSystemService(KeyguardManager::class.java).requestDismissKeyguard(this, null)
        else @Suppress("DEPRECATION") window.addFlags(WindowManager.LayoutParams.FLAG_DISMISS_KEYGUARD)
        Handler(Looper.getMainLooper()).postDelayed({ finish() }, 1500)
    }
}
