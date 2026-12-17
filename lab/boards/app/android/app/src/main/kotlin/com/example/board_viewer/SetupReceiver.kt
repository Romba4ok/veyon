package com.example.board_viewer

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent

// Ключ админа при настройке по ADB (pc/admin.py: adb_setup):
//   am broadcast -n com.example.board_viewer/.SetupReceiver -a com.example.board_viewer.SET_KEY --es key <ключ>
// В манифесте приёмник закрыт разрешением DUMP: его есть у ADB (shell) и системы, но не у обычных приложений.
// Поэтому другое приложение на доске не может подсунуть свой ключ и забрать управление.
class SetupReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val k = intent.getStringExtra("key") ?: return
        if (!Regex("[0-9a-fA-F]{16,128}").matches(k)) return
        Agent.start(context)
        Agent.setKey(k)
    }
}
