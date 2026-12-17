package com.example.board_viewer

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.pm.PackageInstaller
import android.util.Log

// Итог установки обновления (ControlService.update). Если системе нужно согласие - открываем её окно «Установить»,
// кнопку в нём нажимает служба управления. Открываем от службы: ей Android разрешает окна из фона.
class InstallReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        when (intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE)) {
            PackageInstaller.STATUS_PENDING_USER_ACTION -> {
                @Suppress("DEPRECATION")
                val confirm = intent.getParcelableExtra<Intent>(Intent.EXTRA_INTENT) ?: return
                (ControlService.instance ?: context).startActivity(confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
            }
            PackageInstaller.STATUS_SUCCESS -> Unit // процесс сейчас перезапустится с новой версией
            else -> {
                ControlService.installAsked = 0L
                Log.w("InstallReceiver", "обновление не установилось: ${intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE)}")
            }
        }
    }
}
