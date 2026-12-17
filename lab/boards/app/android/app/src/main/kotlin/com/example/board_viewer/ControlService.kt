package com.example.board_viewer

import android.accessibilityservice.AccessibilityService
import android.accessibilityservice.GestureDescription
import android.app.PendingIntent
import android.content.Intent
import android.content.pm.PackageInstaller
import android.media.AudioManager
import android.graphics.Path
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.PowerManager
import android.os.SystemClock
import android.provider.Settings
import android.util.DisplayMetrics
import android.util.Log
import android.view.View
import android.view.WindowManager
import android.view.accessibility.AccessibilityEvent
import android.view.accessibility.AccessibilityNodeInfo
import java.net.URL
import kotlin.concurrent.thread

// Служба спец. возможностей: касания, кнопки, текст и меню питания по командам консоли админа.
class ControlService : AccessibilityService() {
    companion object {
        @Volatile
        var instance: ControlService? = null

        // тексты кнопок в меню питания разных прошивок; сравниваем всю надпись, чтобы не нажать «Выключить звук»
        private val POWER_OFF = Regex("(?i)выключить|выключение|отключить питание|завершение работы|power off|shut ?down")
        private val RESTART = Regex("(?i)перезагрузить|перезагрузка|перезапустить|перезапуск|restart|reboot")
        private val CONFIRM = Regex("(?i)ok|ок|да|yes")

        // окно установки обновления, открытое нашим же запросом: кнопки подтверждения (MIUI сначала спрашивает «Продолжить»)
        private val INSTALL = Regex("(?i)установить|обновить|install|update|продолжить|продолжить установку|continue")

        @Volatile
        var installAsked = 0L

        // вопрос о записи экрана: кнопка согласия и выбор «весь экран» (Android 14+)
        private val START = Regex("(?i)начать|начать сейчас|начать запись|start|start now")
        private val ENTIRE = Regex("(?i)весь экран|экран целиком|entire screen|share entire screen")
        private val SINGLE = Regex("(?i)одно приложение|a single app|single app")

        private const val NO_FIELD = "на устройстве нет поля ввода в фокусе: нажмите на поле на экране"

        // null - выполнено, иначе текст ошибки для консоли
        fun run(u: Uri): String? {
            val s = instance ?: return "служба управления выключена: на устройстве откройте «Удалённое управление»"
            fun f(n: String) = u.getQueryParameter(n)?.toFloatOrNull() ?: 0f
            val c = u.getQueryParameter("c")
            // экран погашен: касание его будит, как первое касание пальцем; остальные команды будят и выполняются
            if (!s.awake()) {
                s.wake()
                if (c == "tap" || c == "swipe") return null
            }
            return when (c) {
                "tap" -> s.swipe(f("x"), f("y"), f("x"), f("y"), f("ms").toLong().coerceIn(50, 3000)) // ms ≥ 500 - долгое нажатие
                "swipe" -> s.swipe(f("x"), f("y"), f("x2"), f("y2"), f("ms").toLong().coerceIn(50, 3000))
                "back" -> s.global(GLOBAL_ACTION_BACK)
                "home" -> s.global(GLOBAL_ACTION_HOME)
                "recents" -> s.global(GLOBAL_ACTION_RECENTS)
                "text" -> s.text(u.getQueryParameter("t") ?: "")
                "type" -> s.type(u.getQueryParameter("t") ?: "")
                "key" -> s.key(u.getQueryParameter("kc") ?: "") // "k" - ключ админа
                "wake" -> null // уже разбудили выше, если экран был погашен
                "sleep" -> if (Build.VERSION.SDK_INT >= 28) s.global(GLOBAL_ACTION_LOCK_SCREEN) else "погасить экран можно на Android 9 и новее"
                "msg" -> s.message(u.getQueryParameter("t") ?: "", u.getQueryParameter("min")?.toIntOrNull() ?: 0)
                "vol" -> s.volume(f("v").toInt())
                "bright" -> s.brightness(f("v").toInt())
                "open" -> s.open(u.getQueryParameter("u") ?: "")
                "launch" -> s.launch(u.getQueryParameter("p") ?: "")
                "update" -> s.update(u.getQueryParameter("u") ?: "")
                "cast" -> s.cast(u.getQueryParameter("addr") ?: "", u.getQueryParameter("name") ?: "")
                "uncast" -> s.cast("", "")
                "poweroff" -> s.powerMenu(POWER_OFF)
                "reboot" -> s.powerMenu(RESTART)
                else -> "неизвестная команда"
            }
        }
    }

    override fun onServiceConnected() {
        instance = this
        Agent.start(this) // служба поднимается системой после загрузки раньше, чем приложение
        // после обновления приложения или его остановки система снова подключает службу, а приложение само не встаёт:
        // открываем его, чтобы снова пошла картинка экрана для админа (служба спец. возможностей может открывать окна из фона)
        if (Agent.key().isNotEmpty() && !CaptureService.running) {
            try {
                startActivity(Intent(this, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
            } catch (e: Exception) {
                Log.w("ControlService", "приложение не открылось", e)
            }
        }
    }

    override fun onUnbind(intent: android.content.Intent?): Boolean {
        instance = null
        return super.onUnbind(intent)
    }

    // Вопрос «Начать запись экрана?», который только что открыло наше приложение, подтверждаем сами: иначе после каждой
    // перезагрузки доски к ней надо подходить. Только 20 с после запроса и только в чужом (системном) окне.
    // Android 14+: в вопросе по умолчанию «Одно приложение» - сначала переключаем на «Весь экран».
    // shortcut: кнопки ищутся по тексту; на прошивке с другими надписями «Начать» один раз нажимают руками.
    override fun onAccessibilityEvent(event: AccessibilityEvent?) {
        val ia = installAsked
        if (event != null && ia != 0L && event.packageName?.contains("packageinstaller") == true) {
            if (SystemClock.uptimeMillis() - ia > 120_000) installAsked = 0L else click(INSTALL)
        }
        val t = CaptureService.consentAsked
        if (event == null || t == 0L || event.packageName == packageName) return
        if (SystemClock.uptimeMillis() - t > 20_000) {
            CaptureService.consentAsked = 0L
            return
        }
        if (click(START)) CaptureService.consentAsked = 0L
        else if (!click(ENTIRE)) click(SINGLE) // открыть список, на следующем событии выбрать «Весь экран»
    }
    override fun onInterrupt() {}

    private fun swipe(x: Float, y: Float, x2: Float, y2: Float, ms: Long): String? {
        val m = DisplayMetrics()
        @Suppress("DEPRECATION")
        getSystemService(WindowManager::class.java).defaultDisplay.getRealMetrics(m)
        val w = m.widthPixels - 1f
        val h = m.heightPixels - 1f
        val path = Path().apply {
            moveTo(x.coerceIn(0f, 1f) * w, y.coerceIn(0f, 1f) * h)
            lineTo(x2.coerceIn(0f, 1f) * w, y2.coerceIn(0f, 1f) * h)
        }
        val g = GestureDescription.Builder().addStroke(GestureDescription.StrokeDescription(path, 0, ms)).build()
        return if (dispatchGesture(g, null, null)) null else "жест не принят"
    }

    private fun global(action: Int) = if (performGlobalAction(action)) null else "действие не выполнено"

    private fun text(t: String): String? {
        val n = rootInActiveWindow?.findFocus(AccessibilityNodeInfo.FOCUS_INPUT) ?: return "на доске нет поля ввода в фокусе"
        val b = Bundle().apply { putCharSequence(AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE, t) }
        return if (n.performAction(AccessibilityNodeInfo.ACTION_SET_TEXT, b)) null else "поле не принимает текст"
    }

    // ---------- экран ----------

    private fun awake() = getSystemService(PowerManager::class.java).isInteractive

    private fun wake() {
        // 1) WakeLock: включает экран на Android до 13 включительно, на 14+ - с разрешением «Включение экрана».
        //    Нужен, потому что Xiaomi (MIUI) без своих разрешений не пускает окна из фона, и способ 2 там молча не срабатывает.
        try {
            @Suppress("DEPRECATION")
            getSystemService(PowerManager::class.java)
                .newWakeLock(PowerManager.SCREEN_BRIGHT_WAKE_LOCK or PowerManager.ACQUIRE_CAUSES_WAKEUP or PowerManager.ON_AFTER_RELEASE, "caspian:wake")
                .acquire(5000) // экран включён, дальше гаснет по обычному таймауту
        } catch (e: Exception) {
            Log.w("ControlService", "WakeLock не сработал", e)
        }
        // 2) окно поверх блокировки: включает экран и на Android 14+ и снимает блокировку без пароля.
        //    Запускаем от службы спец. возможностей: AOSP разрешает ей открывать окна из фона.
        try {
            startActivity(Intent(this, WakeActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_NO_ANIMATION))
        } catch (e: Exception) {
            Log.w("ControlService", "окно пробуждения не открылось", e)
        }
    }

    // Показать на устройстве трансляцию ПК админа (addr - «ip:порт») или, с пустым addr, вернуть ПК, выбранный на устройстве.
    private fun cast(addr: String, name: String): String? {
        if (addr.isNotEmpty() && !Regex("""\d{1,3}(\.\d{1,3}){3}:\d{1,5}""").matches(addr)) return "неверный адрес трансляции"
        MainActivity.pendingCast = mapOf("addr" to addr, "name" to name.take(40))
        startActivity(
            Intent(this, MainActivity::class.java)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_REORDER_TO_FRONT)
                .putExtra("cast", true)
        )
        return null
    }

    // ---------- сообщение, звук, яркость, запуск ----------

    // Сообщение админа на весь экран (lib/ui.dart: MessageView); пустой текст - убрать. min > 0 - само уберётся через min минут.
    private fun message(t: String, min: Int): String? {
        MainActivity.pendingMsg = mapOf("t" to t.take(300), "min" to min.coerceIn(0, 600).toString())
        startActivity(Intent(this, MainActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_REORDER_TO_FRONT)
            .putExtra("msg", true))
        return null
    }

    private fun volume(v: Int): String? {
        val am = getSystemService(AudioManager::class.java)
        val max = am.getStreamMaxVolume(AudioManager.STREAM_MUSIC)
        am.setStreamVolume(AudioManager.STREAM_MUSIC, (v.coerceIn(0, 100) * max + 50) / 100, 0)
        return null
    }

    private fun brightness(v: Int): String? {
        if (Build.VERSION.SDK_INT >= 23 && !Settings.System.canWrite(this))
            return "нет разрешения менять яркость: на устройстве «Удалённое управление» → «Яркость с ПК»"
        Settings.System.putInt(contentResolver, Settings.System.SCREEN_BRIGHTNESS_MODE, Settings.System.SCREEN_BRIGHTNESS_MODE_MANUAL)
        Settings.System.putInt(contentResolver, Settings.System.SCREEN_BRIGHTNESS, (v.coerceIn(0, 100) * 255 / 100).coerceAtLeast(1))
        return null
    }

    private fun open(u: String): String? {
        if (!Regex("""https?://\S+""").matches(u)) return "неверный адрес"
        return try {
            startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(u)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
            null
        } catch (_: Exception) {
            "на устройстве нет браузера"
        }
    }

    private fun launch(p: String): String? {
        val i = packageManager.getLaunchIntentForPackage(p) ?: return "приложение не найдено"
        startActivity(i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        return null
    }

    // Обновление приложения с ПК админа: скачать APK и поставить через системный установщик. Его вопрос «Установить»
    // подтверждаем сами (onAccessibilityEvent). Android ставит APK, только если он подписан тем же ключом, что и это приложение.
    private fun update(u: String): String? {
        if (!Regex("""http://[\d.]+:\d+/update/[\w.-]+\.apk""").matches(u)) return "неверный адрес обновления"
        if (Build.VERSION.SDK_INT >= 26 && !packageManager.canRequestPackageInstalls())
            return "нет разрешения ставить обновления: на устройстве «Удалённое управление» → «Обновление с ПК»"
        thread {
            try {
                val pi = packageManager.packageInstaller
                val params = PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL)
                if (Build.VERSION.SDK_INT >= 31) params.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_NOT_REQUIRED)
                val id = pi.createSession(params)
                pi.openSession(id).use { s ->
                    s.openWrite("app.apk", 0, -1).use { out ->
                        URL(u).openStream().use { it.copyTo(out) }
                        s.fsync(out)
                    }
                    val flags = PendingIntent.FLAG_UPDATE_CURRENT or (if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0)
                    val done = PendingIntent.getBroadcast(this, 0, Intent(this, InstallReceiver::class.java), flags)
                    installAsked = SystemClock.uptimeMillis()
                    s.commit(done.intentSender)
                }
            } catch (e: Exception) {
                Log.w("ControlService", "обновление не скачалось", e)
            }
        }
        return null // установка идёт в фоне: админ увидит новую версию в окне устройства
    }

    // ---------- клавиатура ПК ----------
    // Нажатия вставляются в поле ввода, где стоит курсор, через ACTION_SET_TEXT: внедрять настоящие нажатия клавиш
    // Android разрешает только системе. Курсор и выделение учитываются, поэтому печатать можно и в середине текста.
    // shortcut: работает в обычных полях ввода (EditText и подобных); в играх и полях, нарисованных не стандартно, - нет.

    private var pwKey: Any? = null // поле пароля, которому принадлежит pwBuf
    private val pwBuf = StringBuilder() // текст пароля читать нельзя (там точки), поэтому помним, что ввели сами

    private class Field(val node: AccessibilityNodeInfo, val text: String, val start: Int, val end: Int)

    private fun field(): Field? {
        val n = (listOfNotNull(rootInActiveWindow) + windows.mapNotNull { it.root })
            .firstNotNullOfOrNull { it.findFocus(AccessibilityNodeInfo.FOCUS_INPUT) } ?: return null
        val text = when {
            n.isPassword -> {
                val k = n.windowId to n.viewIdResourceName
                if (k != pwKey) {
                    pwKey = k
                    pwBuf.clear()
                }
                pwBuf.toString()
            }
            Build.VERSION.SDK_INT >= 26 && n.isShowingHintText -> "" // пустое поле отдаёт подсказку вместо текста
            else -> n.text?.toString() ?: ""
        }
        var s = n.textSelectionStart
        var e = n.textSelectionEnd
        if (s < 0 || e < 0 || s > text.length || e > text.length) {
            s = text.length // курсор неизвестен - пишем в конец
            e = s
        }
        return Field(n, text, minOf(s, e), maxOf(s, e))
    }

    private fun put(f: Field, text: String, cursor: Int): String? {
        val b = Bundle().apply { putCharSequence(AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE, text) }
        if (!f.node.performAction(AccessibilityNodeInfo.ACTION_SET_TEXT, b)) return "поле не принимает текст"
        if (f.node.isPassword) pwBuf.apply { clear(); append(text) }
        select(f.node, cursor)
        return null
    }

    private fun select(n: AccessibilityNodeInfo, at: Int) {
        n.performAction(AccessibilityNodeInfo.ACTION_SET_SELECTION, Bundle().apply {
            putInt(AccessibilityNodeInfo.ACTION_ARGUMENT_SELECTION_START_INT, at)
            putInt(AccessibilityNodeInfo.ACTION_ARGUMENT_SELECTION_END_INT, at)
        })
    }

    private fun type(t: String): String? {
        val f = field() ?: return NO_FIELD
        return put(f, f.text.substring(0, f.start) + t + f.text.substring(f.end), f.start + t.length)
    }

    private fun key(k: String): String? {
        if (k == "Escape") return global(GLOBAL_ACTION_BACK)
        val f = field() ?: return NO_FIELD
        val t = f.text
        val s = f.start
        val e = f.end
        fun prev(i: Int) = if (i > 0) t.offsetByCodePoints(i, -1) else 0 // по символам, а не по половинкам эмодзи
        fun next(i: Int) = if (i < t.length) t.offsetByCodePoints(i, 1) else t.length
        return when (k) {
            "Backspace" -> when {
                s != e -> put(f, t.removeRange(s, e), s)
                s > 0 -> put(f, t.removeRange(prev(s), s), prev(s))
                else -> null
            }
            "Delete" -> when {
                s != e -> put(f, t.removeRange(s, e), s)
                s < t.length -> put(f, t.removeRange(s, next(s)), s)
                else -> null
            }
            "Enter" -> when {
                f.node.isMultiLine -> type("\n")
                Build.VERSION.SDK_INT >= 30 &&
                    f.node.performAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_IME_ENTER.id) -> null
                else -> "поле не поддерживает Enter"
            }
            "ArrowLeft" -> null.also { select(f.node, if (s != e) s else prev(s)) }
            "ArrowRight" -> null.also { select(f.node, if (s != e) e else next(e)) }
            "Home" -> null.also { select(f.node, 0) }
            "End" -> null.also { select(f.node, t.length) }
            "Tab" -> null.also { f.node.focusSearch(View.FOCUS_FORWARD)?.performAction(AccessibilityNodeInfo.ACTION_FOCUS) }
            else -> "клавиша не поддерживается"
        }
    }

    // Открывает меню питания и сам жмёт нужный пункт, затем подтверждение, если прошивка его спрашивает.
    private fun powerMenu(what: Regex): String? {
        if (!performGlobalAction(GLOBAL_ACTION_POWER_DIALOG)) return "меню питания не открылось"
        thread {
            var clicked = false
            repeat(5) {
                Thread.sleep(700)
                if (click(what) || (clicked && click(CONFIRM))) clicked = true
            }
        }
        return null // нажатие идёт в фоне: консоль узнает о выключении по пропаже доски из сети
    }

    private fun click(re: Regex): Boolean {
        val roots = windows.mapNotNull { it.root } + listOfNotNull(rootInActiveWindow)
        for (r in roots) {
            val n = find(r, re, 0) ?: continue
            var c: AccessibilityNodeInfo? = n
            while (c != null && !c.isClickable) c = c.parent
            if (c?.performAction(AccessibilityNodeInfo.ACTION_CLICK) == true) return true
        }
        return false
    }

    private fun find(n: AccessibilityNodeInfo, re: Regex, depth: Int): AccessibilityNodeInfo? {
        val label = (n.text ?: n.contentDescription)?.toString()?.trim()
        if (label != null && re.matches(label)) return n
        if (depth > 30) return null
        for (i in 0 until n.childCount) n.getChild(i)?.let { ch -> find(ch, re, depth + 1)?.let { return it } }
        return null
    }
}
