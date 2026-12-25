package com.example.board_viewer

import android.app.Activity
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Intent
import android.content.pm.ServiceInfo
import android.graphics.Bitmap
import android.graphics.Matrix
import android.graphics.PixelFormat
import android.hardware.display.DisplayManager
import android.hardware.display.VirtualDisplay
import android.media.ImageReader
import android.media.projection.MediaProjection
import android.media.projection.MediaProjectionManager
import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.os.IBinder
import android.os.SystemClock
import android.util.DisplayMetrics
import android.view.Display
import android.view.WindowManager
import java.io.ByteArrayOutputStream

// Снимает экран доски для окна «Экран доски» в Master на Android до 11 (на 11+ снимает ControlService). Хранит последний кадр, JPEG делает по запросу.
class CaptureService : Service() {
    companion object {
        @Volatile
        var running = false

        @Volatile
        var consentAsked = 0L // когда приложение открыло системный вопрос о записи экрана (uptimeMillis), 0 - не ждём
        private val lock = Any()
        private var frame: Bitmap? = null // ширина = rowStride, справа может быть мусор выравнивания
        private var frameW = 0 // ширина картинки в кадре без мусора выравнивания

        @Volatile
        var askedAt = 0L // последний запрос кадра: без запросов 2 минуты запись выключается сама

        fun jpeg(w: Int): ByteArray? = synchronized(lock) {
            askedAt = SystemClock.uptimeMillis()
            val f = frame ?: return null
            val s = w.coerceIn(64, frameW).toFloat() / frameW
            val img = Bitmap.createBitmap(f, 0, 0, frameW, f.height, Matrix().apply { setScale(s, s) }, true)
            ByteArrayOutputStream().also { img.compress(Bitmap.CompressFormat.JPEG, 82, it) }.toByteArray()
        }
    }

    private val worker = HandlerThread("capture").apply { start() }
    private val handler = Handler(worker.looper)
    private var projection: MediaProjection? = null
    private var display: VirtualDisplay? = null
    private var reader: ImageReader? = null
    private var last = 0L
    private var capW = 0
    private var capH = 0

    // Экран повернули: запись перестраивается под новую ориентацию, иначе горизонтальная картинка сжималась бы
    // в вертикальную рамку. Окно админа само подстраивается под пропорции кадра, касания считаются по текущему экрану.
    private val rotation = object : DisplayManager.DisplayListener {
        override fun onDisplayAdded(id: Int) {}
        override fun onDisplayRemoved(id: Int) {}
        override fun onDisplayChanged(id: Int) {
            if (id == Display.DEFAULT_DISPLAY) resize()
        }
    }

    /** Размер записи под текущую ориентацию: ширина не больше 1280, пропорции экрана, чётные стороны. */
    private fun target(): Triple<Int, Int, Int> {
        val m = DisplayMetrics()
        @Suppress("DEPRECATION")
        getSystemService(WindowManager::class.java).defaultDisplay.getRealMetrics(m)
        val w = minOf(1600, m.widthPixels) / 2 * 2
        return Triple(w, m.heightPixels * w / m.widthPixels / 2 * 2, m.densityDpi)
    }

    private fun newReader(w: Int, h: Int): ImageReader {
        val r = ImageReader.newInstance(w, h, PixelFormat.RGBA_8888, 2)
        r.setOnImageAvailableListener({ rd ->
            // после поворота старый буфер закрыт, а его событие ещё могло стоять в очереди
            val img = (try { rd.acquireLatestImage() } catch (_: IllegalStateException) { null }) ?: return@setOnImageAvailableListener
            try {
                val now = SystemClock.uptimeMillis()
                // копия кадра стоит процессора доски: только пока окно «Экран доски» спрашивает кадры (последние 1,5 с)
                if (now - last >= 100 && now - askedAt < 1500) {
                    last = now
                    val pl = img.planes[0]
                    synchronized(lock) {
                        val rowW = pl.rowStride / pl.pixelStride
                        // у части прошивок в буфере нет хвоста выравнивания последней строки: целых строк тогда height - 1,
                        // а copyPixelsFromBuffer на нехватку бросает исключение и роняет приложение
                        val rows = minOf(img.height, pl.buffer.remaining() / pl.rowStride)
                        if (frame?.width != rowW || frame?.height != rows) frame = Bitmap.createBitmap(rowW, rows, Bitmap.Config.ARGB_8888)
                        frame!!.copyPixelsFromBuffer(pl.buffer)
                        frameW = img.width
                    }
                }
            } finally {
                img.close()
            }
        }, handler)
        return r
    }

    private fun resize() {
        val d = display ?: return
        val (w, h, dpi) = target()
        if (w == capW && h == capH) return
        val old = reader
        val r = newReader(w, h)
        capW = w
        capH = h
        d.resize(w, h, dpi)
        d.surface = r.surface
        reader = r
        old?.close()
        last = 0L // первый кадр новой ориентации - сразу
    }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        @Suppress("DEPRECATION")
        val data = intent?.getParcelableExtra<Intent>("data")
        if (data == null || running) return START_NOT_STICKY
        startForeground()
        val p = getSystemService(MediaProjectionManager::class.java).getMediaProjection(Activity.RESULT_OK, data)
        if (p == null) { // разрешение уже использовано или отозвано
            stopSelf()
            return START_NOT_STICKY
        }
        projection = p
        p.registerCallback(object : MediaProjection.Callback() {
            override fun onStop() = stopSelf()
        }, handler) // Android 14+ требует колбэк до createVirtualDisplay

        val (w, h, dpi) = target()
        capW = w
        capH = h
        val r = newReader(w, h)
        reader = r
        display = p.createVirtualDisplay("caspian", w, h, dpi,
            DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR, r.surface, null, handler)
        getSystemService(DisplayManager::class.java).registerDisplayListener(rotation, handler)
        running = true
        askedAt = SystemClock.uptimeMillis()
        // окно «Экран доски» на ПК закрыли - запись не держим: она занимает процессор доски и показывает значок
        handler.postDelayed(object : Runnable {
            override fun run() {
                if (SystemClock.uptimeMillis() - askedAt > 120_000) stopSelf() else handler.postDelayed(this, 15_000)
            }
        }, 15_000)
        return START_NOT_STICKY
    }

    private fun startForeground() {
        val n = if (Build.VERSION.SDK_INT >= 26) {
            getSystemService(NotificationManager::class.java).createNotificationChannel(
                NotificationChannel("agent", "Экран доски на ПК", NotificationManager.IMPORTANCE_LOW))
            Notification.Builder(this, "agent")
        } else {
            @Suppress("DEPRECATION") Notification.Builder(this)
        }.setSmallIcon(R.mipmap.ic_launcher).setContentTitle("CaspianScreen").setContentText("Экран доски виден на ПК").build()
        if (Build.VERSION.SDK_INT >= 29) startForeground(1, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION)
        else startForeground(1, n)
    }

    override fun onDestroy() {
        running = false
        getSystemService(DisplayManager::class.java).unregisterDisplayListener(rotation)
        display?.release()
        projection?.stop()
        reader?.close()
        synchronized(lock) { frame = null }
        worker.quitSafely()
        super.onDestroy()
    }
}
