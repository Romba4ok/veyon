package com.example.board_viewer

import android.accessibilityservice.AccessibilityService
import android.accessibilityservice.GestureDescription
import android.content.Intent
import android.graphics.Bitmap
import android.graphics.Path
import android.media.AudioManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.PowerManager
import android.os.SystemClock
import android.util.DisplayMetrics
import android.util.Log
import android.view.Display
import android.view.View
import android.view.WindowManager
import android.view.accessibility.AccessibilityEvent
import android.view.accessibility.AccessibilityNodeInfo
import java.io.ByteArrayOutputStream
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread

// Служба спец. возможностей: управление доской с ПК (окно «Экран доски» в Master -> caspian-host -> /h/cmd, /h/shot).
// Касания и свайпы - жестами, «Назад/Домой/Приложения» - системными действиями, текст - в поле ввода в фокусе.
// Снимок экрана на Android 11+ тоже делает она (takeScreenshot, без вопроса о записи экрана).
// Включается один раз: «Настройки» -> «Спец. возможности» -> CaspianScreen. Восстановлено из прежней версии (коммит 144b98aac).
class ControlService : AccessibilityService() {
    companion object {
        @Volatile
        var instance: ControlService? = null

        // тексты кнопок в меню питания разных прошивок; сравниваем всю надпись, чтобы не нажать «Выключить звук»
        private val POWER_OFF = Regex("(?i)выключить|выключение|отключить питание|завершение работы|power off|shut ?down")
        private val RESTART = Regex("(?i)перезагрузить|перезагрузка|перезапустить|перезапуск|restart|reboot")
        private val CONFIRM = Regex("(?i)ok|ок|да|yes")
        // «погасить экран» у интерактивных панелей: режим ожидания / подсветка в меню питания
        private val STANDBY = Regex("(?i).*(ожидани|спящ|сон|standby|sleep|выключить экран|экран выкл|погасить|screen off|подсветк|backlight|энергосбер).*")

        // окно установки обновления, открытое нашим же запросом (AppUpdate): кнопки подтверждения
        private val INSTALL = Regex("(?i)установить|обновить|install|update|продолжить|продолжить установку|continue")

        @Volatile
        var installAsked = 0L // когда AppUpdate открыл окно «Установить» (uptimeMillis), 0 - не ждём

        // вопрос о записи экрана (CaptureService, Android до 11): кнопка согласия и выбор «весь экран» (Android 14+)
        private val START = Regex("(?i)начать|начать сейчас|начать запись|start|start now")
        private val ENTIRE = Regex("(?i)весь экран|экран целиком|entire screen|share entire screen")
        private val SINGLE = Regex("(?i)одно приложение|a single app|single app")

        private const val NO_FIELD = "на доске нет поля ввода в фокусе: нажмите на поле на экране"
        const val OFF = "off"

        // null - выполнено, иначе текст ошибки для ПК; OFF - служба выключена (на доске открываются её настройки)
        fun run(p: Map<String, String>): String? {
            val s = instance ?: return OFF
            fun f(n: String) = p[n]?.toFloatOrNull() ?: 0f
            val c = p["c"]
            // экран погашен: касание его будит, как первое касание пальцем; остальные команды будят и выполняются
            if (!s.awake()) {
                s.wake()
                if (c == "tap" || c == "swipe" || c == "down" || c == "move" || c == "up") return null
            }
            return when (c) {
                "tap" -> s.swipe(f("x"), f("y"), f("x"), f("y"), f("ms").toLong().coerceIn(50, 3000)) // ms ≥ 500 - долгое нажатие
                "swipe" -> s.swipe(f("x"), f("y"), f("x2"), f("y2"), f("ms").toLong().coerceIn(50, 3000))
                // живой штрих из окна «Экран доски»: палец держится, пока на ПК нажата кнопка мыши (рисование)
                "down" -> s.strokeDown(f("x"), f("y"))
                "move" -> s.strokeMove(p["pts"] ?: "")
                "up" -> s.strokeUp(f("x"), f("y"))
                "back" -> s.global(GLOBAL_ACTION_BACK)
                "home" -> s.global(GLOBAL_ACTION_HOME)
                "recents" -> s.global(GLOBAL_ACTION_RECENTS)
                "type" -> s.type(p["t"] ?: "")
                "key" -> s.key(p["kc"] ?: "")
                "wake" -> null // уже разбудили выше, если экран был погашен
                "sleep" -> s.sleep()
                "powerdialog" -> s.global(GLOBAL_ACTION_POWER_DIALOG) // только открыть меню питания (посмотреть его пункты с ПК)
                "volup" -> s.volumeStep(android.media.AudioManager.ADJUST_RAISE)
                "voldown" -> s.volumeStep(android.media.AudioManager.ADJUST_LOWER)
                "mute" -> s.volumeStep(android.media.AudioManager.ADJUST_TOGGLE_MUTE)
                "vol" -> s.volume(f("v").toInt())
                "open" -> s.open(p["u"] ?: "")
                "launch" -> s.launch(p["p"] ?: "")
                "poweroff" -> s.powerMenu(POWER_OFF)
                "reboot" -> s.powerMenu(RESTART)
                else -> "неизвестная команда"
            }
        }

        val notes = ArrayList<String>()
        fun notes(): String = synchronized(notes) { notes.joinToString(" | ") } + (if (instance?.pieces == true) " [кусками]" else "")

        // ---------- снимок экрана (Android 11+) ----------
        private val shotLock = Any()
        private var shotAt = 0L
        private var shotJpeg: ByteArray? = null
        private var shotWidth = 0

        /** JPEG экрана шириной до w. Android даёт снимок не чаще раза в ~1/3 с: чаще - отдаём прошлый. null - не вышло. */
        fun screenshot(w: Int): ByteArray? {
            val s = instance ?: return null
            if (Build.VERSION.SDK_INT < 30) return null
            synchronized(shotLock) {
                val now = SystemClock.uptimeMillis()
                if (shotJpeg != null && shotWidth == w && now - shotAt < 400) return shotJpeg
                val done = CountDownLatch(1)
                var out: ByteArray? = null
                s.takeScreenshot(Display.DEFAULT_DISPLAY, s.mainExecutor, object : TakeScreenshotCallback {
                    override fun onSuccess(r: ScreenshotResult) {
                        try {
                            val hw = Bitmap.wrapHardwareBuffer(r.hardwareBuffer, r.colorSpace)
                            r.hardwareBuffer.close()
                            if (hw != null) {
                                val sw = w.coerceIn(64, hw.width)
                                val soft = hw.copy(Bitmap.Config.ARGB_8888, false)
                                val img = if (sw < soft.width) Bitmap.createScaledBitmap(soft, sw, soft.height * sw / soft.width, true) else soft
                                out = ByteArrayOutputStream().also { img.compress(Bitmap.CompressFormat.JPEG, 82, it) }.toByteArray()
                            }
                        } catch (e: Exception) {
                            Log.w("ControlService", "снимок не сжался", e)
                        }
                        done.countDown()
                    }

                    override fun onFailure(code: Int) {
                        done.countDown()
                    }
                })
                done.await(3, TimeUnit.SECONDS)
                if (out != null) {
                    shotJpeg = out
                    shotAt = SystemClock.uptimeMillis()
                    shotWidth = w
                }
                return out ?: shotJpeg
            }
        }
    }

    override fun onServiceConnected() {
        instance = this
        HostAgent.start(this) // служба поднимается системой после загрузки раньше, чем приложение
    }

    override fun onUnbind(intent: Intent?): Boolean {
        instance = null
        return super.onUnbind(intent)
    }

    // Окна, которые открыло само приложение, подтверждаем сами, иначе к доске надо подходить:
    // «Установить» у обновления с ПК (2 минуты после запроса) и «Начать запись экрана» (20 с, Android до 11).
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

    // ---------- живой штрих ----------
    // Один жест, продолжаемый кусками (StrokeDescription.continueStroke, Android 8+): куски отправляются строго по одному,
    // следующий - когда система закончила прошлый; накопившиеся точки сливаются в один кусок.
    private val main = android.os.Handler(android.os.Looper.getMainLooper())
    private var stroke: GestureDescription.StrokeDescription? = null
    private var strokeLast: android.graphics.PointF? = null
    private val strokePending = ArrayList<android.graphics.PointF>()
    private var strokeEnd = false
    private var strokeBusy = false
    // прошивка не продолжает жест (continueStroke отказал или жест отменён) - дальше штрих кусками-ломаными:
    // концы кусков совпадают, на доске линия сплошная, но перетаскивать предметы так нельзя
    private var pieces = false

    private fun screenPoint(x: Float, y: Float): android.graphics.PointF {
        val m = DisplayMetrics()
        @Suppress("DEPRECATION")
        getSystemService(WindowManager::class.java).defaultDisplay.getRealMetrics(m)
        return android.graphics.PointF(x.coerceIn(0f, 1f) * (m.widthPixels - 1), y.coerceIn(0f, 1f) * (m.heightPixels - 1))
    }

    private fun strokeDown(x: Float, y: Float): String? {
        if (Build.VERSION.SDK_INT < 26) return swipe(x, y, x, y, 60)
        val p = screenPoint(x, y)
        main.post {
            stroke = null
            strokeLast = p
            strokePending.clear()
            strokePending.add(p)
            strokeEnd = false
            pumpStroke()
        }
        return null
    }

    private fun strokeMove(pts: String): String? {
        if (Build.VERSION.SDK_INT < 26) return null
        val points = pts.split(';').mapNotNull { part ->
            val xy = part.split(',')
            val x = xy.getOrNull(0)?.toFloatOrNull()
            val y = xy.getOrNull(1)?.toFloatOrNull()
            if (x == null || y == null) null else screenPoint(x, y)
        }
        main.post {
            strokePending.addAll(points)
            pumpStroke()
        }
        return null
    }

    private fun strokeUp(x: Float, y: Float): String? {
        if (Build.VERSION.SDK_INT < 26) return null
        val p = screenPoint(x, y)
        main.post {
            strokePending.add(p)
            strokeEnd = true
            pumpStroke()
        }
        return null
    }

    private fun pumpStroke() {
        if (strokeBusy || Build.VERSION.SDK_INT < 26) return
        if (strokePending.isEmpty() && !(strokeEnd && stroke != null)) return
        val from = strokeLast ?: strokePending.firstOrNull() ?: return
        val path = Path().apply {
            moveTo(from.x, from.y)
            if (strokePending.isEmpty() || strokePending.all { it.x == from.x && it.y == from.y }) lineTo(from.x + 1f, from.y)
            else strokePending.forEach { lineTo(it.x, it.y) }
        }
        var length = 0f
        var prev = from
        for (p in strokePending) {
            length += Math.hypot((p.x - prev.x).toDouble(), (p.y - prev.y).toDouble()).toFloat()
            prev = p
        }
        strokeLast = prev
        strokePending.clear()
        val end = strokeEnd
        val ms = (length / 3f).toLong().coerceIn(16, 400) // примерно с той же скоростью, что вела мышь
        val current = stroke
        val next = try {
            when {
                pieces -> GestureDescription.StrokeDescription(path, 0, ms, false)
                current == null -> GestureDescription.StrokeDescription(path, 0, ms, !end)
                else -> current.continueStroke(path, 0, ms, !end)
            }
        } catch (e: Exception) {
            note("штрих: ${e.javaClass.simpleName} ${e.message}")
            pieces = true
            try {
                GestureDescription.StrokeDescription(path, 0, ms, false)
            } catch (e2: Exception) {
                note("кусок: ${e2.message}")
                strokeBusy = false
                return
            }
        }
        stroke = if (end || pieces) null else next
        if (end) strokeEnd = false
        strokeBusy = true
        val done = object : GestureResultCallback() {
            override fun onCompleted(gestureDescription: GestureDescription?) {
                strokeBusy = false
                pumpStroke()
            }

            override fun onCancelled(gestureDescription: GestureDescription?) {
                strokeBusy = false
                if (stroke != null) {
                    note("жест отменён системой: дальше кусками")
                    pieces = true
                }
                stroke = null // следующий кусок начнёт новый
                pumpStroke()
            }
        }
        if (!dispatchGesture(GestureDescription.Builder().addStroke(next).build(), done, main)) {
            note("dispatchGesture отказал")
            strokeBusy = false
            stroke = null
        }
    }

    // последние ошибки жестов - в /h/state, чтобы разбирать с ПК без adb
    private fun note(text: String) {
        Log.w("ControlService", text)
        synchronized(notes) {
            notes.add(text)
            while (notes.size > 8) notes.removeAt(0)
        }
    }

    // Погасить экран: системная блокировка (на телефонах гасит экран), а если экран остался гореть - пункт «режим
    // ожидания» в меню питания (у интерактивных панелей блокировка подсветку не выключает)
    private fun sleep(): String? {
        if (Build.VERSION.SDK_INT >= 28) performGlobalAction(GLOBAL_ACTION_LOCK_SCREEN)
        thread {
            Thread.sleep(1500)
            if (awake()) {
                note("блокировка экран не погасила: пробую меню питания")
                if (performGlobalAction(GLOBAL_ACTION_POWER_DIALOG)) {
                    var clicked = false
                    repeat(4) {
                        Thread.sleep(700)
                        if (!clicked && click(STANDBY)) clicked = true
                    }
                    if (!clicked) {
                        note("в меню питания нет пункта ожидания")
                        performGlobalAction(GLOBAL_ACTION_BACK)
                    }
                }
            }
        }
        return null
    }

    private fun volumeStep(direction: Int): String? {
        getSystemService(android.media.AudioManager::class.java)
            .adjustStreamVolume(android.media.AudioManager.STREAM_MUSIC, direction, android.media.AudioManager.FLAG_SHOW_UI)
        return null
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

    private fun volume(v: Int): String? {
        val am = getSystemService(AudioManager::class.java)
        val max = am.getStreamMaxVolume(AudioManager.STREAM_MUSIC)
        am.setStreamVolume(AudioManager.STREAM_MUSIC, (v.coerceIn(0, 100) * max + 50) / 100, 0)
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
