package com.example.board_viewer

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioTrack
import android.media.MediaCodec
import android.media.MediaFormat
import android.os.Build
import android.util.Log
import android.view.Surface
import io.flutter.view.TextureRegistry
import java.io.DataInputStream
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.concurrent.thread

/**
 * Приёмник потока /stream2 (docs/PROTOCOL.md §3а): кадры H.264 и AAC приходят по одному и сразу уходят в системные декодеры.
 * Нет ни разбора MPEG-TS, ни буфера плеера: картинка рисуется, как только декодирована, звук - через AudioTrack с малым запасом.
 * Видео выводится в текстуру Flutter (виджет Texture). Задержка = сеть + кодек, обычно 100-300 мс.
 *
 * События в Dart ([emit]): size {w,h}, playing {}, stats {fps, dropped, decoder, hw, lag}, ended {error, status, body}.
 */
class NativeVideo(textures: TextureRegistry, context: android.content.Context, private val emit: (Map<String, Any?>) -> Unit) {
    // Wi-Fi без энергосбережения на время показа: иначе Android придерживает пакеты, и картинка рвётся паузами по полсекунды и больше
    @Suppress("DEPRECATION")
    private val wifiLock = try {
        (context.applicationContext.getSystemService(android.content.Context.WIFI_SERVICE) as android.net.wifi.WifiManager)
            .createWifiLock(if (Build.VERSION.SDK_INT >= 29) android.net.wifi.WifiManager.WIFI_MODE_FULL_LOW_LATENCY else android.net.wifi.WifiManager.WIFI_MODE_FULL_HIGH_PERF, "caspian-video")
            .apply { setReferenceCounted(false) }
    } catch (_: Exception) {
        null
    }

    private val entry = textures.createSurfaceTexture()
    private val surface = Surface(entry.surfaceTexture())
    val textureId: Long get() = entry.id()

    private var gen = 0
    private val stopFlag = AtomicBoolean(true)
    private var worker: Thread? = null
    @Volatile private var conn: HttpURLConnection? = null

    @Synchronized
    fun open(url: String) {
        stopInner()
        stopFlag.set(false)
        val g = ++gen
        worker = thread(isDaemon = true, name = "native-video") { run(url, g) }
    }

    @Synchronized
    fun stop() = stopInner()

    private fun stopInner() {
        stopFlag.set(true)
        try {
            conn?.disconnect()
        } catch (_: Exception) {
        }
        val w = worker
        worker = null
        if (w != null && w !== Thread.currentThread()) w.join(3000)
    }

    @Synchronized
    fun dispose() {
        stopInner()
        surface.release()
        entry.release()
    }

    private fun alive(g: Int) = !stopFlag.get() && g == gen

    private fun run(url: String, g: Int) {
        var video: VideoOut? = null
        var audio: AudioOut? = null
        try {
            wifiLock?.acquire()
        } catch (_: Exception) {
        }
        try {
            val c = URL(url).openConnection() as HttpURLConnection
            conn = c
            c.connectTimeout = 5000
            c.readTimeout = 8000 // ПК шлёт хотя бы пустой кадр раз в 2 с: тишина дольше - обрыв (Wi-Fi может замереть на пару секунд)
            c.useCaches = false
            c.instanceFollowRedirects = false
            val st = c.responseCode
            if (st != 200) {
                val body = try {
                    (c.errorStream ?: c.inputStream)?.use { HostLink.readCapped(it, 4096) } ?: ""
                } catch (_: Exception) {
                    ""
                }
                if (alive(g)) emit(mapOf("t" to "ended", "status" to st, "body" to body))
                return
            }
            val inp = DataInputStream(java.io.BufferedInputStream(c.inputStream, 1 shl 16))
            val head = ByteArray(14)
            var payload = ByteArray(1 shl 18)
            var lastStats = System.nanoTime()
            var announced = false
            var lastSps: ByteArray? = null
            var base = Long.MIN_VALUE
            var behind = 0L
            while (alive(g)) {
                inp.readFully(head)
                val type = head[0].toInt() and 0xFF
                val key = (head[1].toInt() and 1) != 0
                val len = le32(head, 2)
                val us = le64(head, 6)
                if (len < 0 || len > (8 shl 20)) throw java.io.IOException("bad frame")
                if (len > payload.size) payload = ByteArray(len)
                if (len > 0) inp.readFully(payload, 0, len)
                when (type) {
                    1 -> {
                        // новое разрешение (ПК сменил качество): декодер заново, иначе картинка рисуется в углу старого размера
                        if (key) {
                            val sps = spsOf(payload, len)
                            if (sps != null && lastSps != null && !sps.contentEquals(lastSps)) {
                                video?.release()
                                video = null
                            }
                            if (sps != null) lastSps = sps
                        }
                        if (video == null) {
                            if (!key) continue // декодер поднимаем на ключевом кадре: в нём SPS с размером картинки
                            val (vw, vh) = lastSps?.let { spsSize(it) } ?: Pair(1920, 1080)
                            entry.surfaceTexture().setDefaultBufferSize(vw, vh) // текстура Flutter того же размера, иначе кадр рисуется в углу
                            video = VideoOut(surface, vw, vh, emit)
                        }
                        video.frame(payload, len, us, key)
                        // отставание приёма: насколько этот кадр пришёл позже, чем в лучший момент (растёт - очередь копится в сети)
                        val d = android.os.SystemClock.elapsedRealtime() - us / 1000
                        if (base == Long.MIN_VALUE || d < base) base = d
                        behind = d - base
                        if (!announced && video.shown > 0) {
                            announced = true
                            emit(mapOf("t" to "playing"))
                        }
                    }
                    2 -> {
                        if (audio == null) audio = AudioOut.create(payload, len)
                        audio?.frame(payload, len, us)
                    }
                }
                val now = System.nanoTime()
                if (now - lastStats > 1_000_000_000L) {
                    lastStats = now
                    video?.let {
                        val st = it.stats() + mapOf("behind" to behind)
                        Log.d("NativeVideo", "$st")
                        emit(st)
                    }
                }
            }
        } catch (e: Exception) {
            if (alive(g)) emit(mapOf("t" to "ended", "error" to (e.javaClass.simpleName + ": " + (e.message ?: ""))))
        } finally {
            try {
                if (wifiLock?.isHeld == true) wifiLock.release()
            } catch (_: Exception) {
            }
            video?.release()
            audio?.release()
            try {
                conn?.disconnect()
            } catch (_: Exception) {
            }
        }
    }

    /** NAL SPS (тип 7) из кадра Annex B, без стартового кода; нет - null. */
    private fun spsOf(d: ByteArray, len: Int): ByteArray? {
        var i = 0
        while (i + 3 < len) {
            if (d[i].toInt() == 0 && d[i + 1].toInt() == 0 && d[i + 2].toInt() == 1) {
                val start = i + 3
                if (start < len && (d[start].toInt() and 0x1F) == 7) {
                    var e = start + 1
                    while (e + 2 < len && !(d[e].toInt() == 0 && d[e + 1].toInt() == 0 && (d[e + 2].toInt() == 1 || d[e + 2].toInt() == 0))) e++
                    return d.copyOfRange(start, if (e + 2 < len) e else len)
                }
                i = start
            } else i++
        }
        return null
    }

    /** Размер картинки из SPS (H.264 7.3.2.1.1): ширина и высота с учётом обрезки; не разобрался - null. */
    internal fun spsSize(nal: ByteArray): Pair<Int, Int>? = try {
        val rb = java.io.ByteArrayOutputStream()
        var zeros = 0
        for (i in 1 until nal.size) { // без байта заголовка NAL и без байтов 0x03 защиты от стартового кода
            val v = nal[i].toInt() and 0xFF
            if (zeros >= 2 && v == 3) {
                zeros = 0
                continue
            }
            zeros = if (v == 0) zeros + 1 else 0
            rb.write(v)
        }
        val r = BitReader(rb.toByteArray())
        val profile = r.u(8)
        r.u(16)
        r.ue()
        var chroma = 1
        if (profile in setOf(100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135)) {
            chroma = r.ue()
            if (chroma == 3) r.u(1)
            r.ue()
            r.ue()
            r.u(1)
            if (r.u(1) == 1) {
                for (i in 0 until if (chroma != 3) 8 else 12) {
                    if (r.u(1) == 1) {
                        var last = 8
                        var next = 8
                        for (j in 0 until if (i < 6) 16 else 64) {
                            if (next != 0) next = (last + r.se() + 256) % 256
                            last = if (next == 0) last else next
                        }
                    }
                }
            }
        }
        r.ue()
        when (r.ue()) {
            0 -> r.ue()
            1 -> {
                r.u(1)
                r.se()
                r.se()
                repeat(r.ue()) { r.se() }
            }
        }
        r.ue()
        r.u(1)
        val wMbs = r.ue() + 1
        val hMap = r.ue() + 1
        val frameMbsOnly = r.u(1)
        if (frameMbsOnly == 0) r.u(1)
        r.u(1)
        var cl = 0
        var cr = 0
        var ct = 0
        var cb = 0
        if (r.u(1) == 1) {
            cl = r.ue()
            cr = r.ue()
            ct = r.ue()
            cb = r.ue()
        }
        val ux = if (chroma == 0 || chroma == 3) 1 else 2
        val uy = (if (chroma == 1) 2 else 1) * (2 - frameMbsOnly)
        val w = wMbs * 16 - (cl + cr) * ux
        val h = (2 - frameMbsOnly) * hMap * 16 - (ct + cb) * uy
        if (w in 16..8192 && h in 16..8192) Pair(w, h) else null
    } catch (_: Exception) {
        null
    }

    private class BitReader(private val b: ByteArray) {
        private var pos = 0
        fun u(n: Int): Int {
            var v = 0
            repeat(n) {
                if (pos >= b.size * 8) throw IllegalStateException("end")
                v = (v shl 1) or ((b[pos shr 3].toInt() shr (7 - (pos and 7))) and 1)
                pos++
            }
            return v
        }
        fun ue(): Int {
            var z = 0
            while (u(1) == 0) {
                z++
                if (z > 31) throw IllegalStateException("ue")
            }
            return ((1 shl z) - 1) + (if (z > 0) u(z) else 0)
        }
        fun se(): Int {
            val k = ue()
            return if (k and 1 == 1) (k + 1) / 2 else -(k / 2)
        }
    }

    private fun le32(b: ByteArray, o: Int) = (b[o].toInt() and 0xFF) or ((b[o + 1].toInt() and 0xFF) shl 8) or ((b[o + 2].toInt() and 0xFF) shl 16) or ((b[o + 3].toInt() and 0xFF) shl 24)

    private fun le64(b: ByteArray, o: Int): Long {
        var r = 0L
        for (i in 7 downTo 0) r = (r shl 8) or (b[o + i].toLong() and 0xFF)
        return r
    }

    /**
     * Декодер H.264 с выводом сразу на поверхность. Сеть никогда не ждёт декодер: кадры идут через короткую очередь (до 6),
     * переполнилась (декодер не успевает) - очередь сбрасывается и кадры пропускаются до ключевого. Так задержка не копится.
     */
    private class VideoOut(surface: Surface, width: Int, height: Int, private val emit: (Map<String, Any?>) -> Unit) {
        private class Item(val data: ByteArray, val us: Long)
        private val codec: MediaCodec = MediaCodec.createDecoderByType("video/avc")
        private val running = AtomicBoolean(true)
        private val queue = java.util.concurrent.ArrayBlockingQueue<Item>(6)
        private val drain: Thread
        private val feed: Thread
        @Volatile var shown = 0L
        @Volatile private var dropped = 0L
        private var waitKey = true
        private var lastShown = 0L
        private var lastT = System.nanoTime()
        private var fps = 0.0
        @Volatile private var w = 0
        @Volatile private var h = 0
        @Volatile private var lag = 0L // мс от подачи кадра в декодер до вывода (последний)
        private val inTimes = java.util.concurrent.ConcurrentHashMap<Long, Long>()
        val name: String = codec.name
        val hardware: Boolean

        init {
            val f = MediaFormat.createVideoFormat("video/avc", width, height)
            f.setInteger(MediaFormat.KEY_LOW_LATENCY, 1)
            f.setInteger(MediaFormat.KEY_PRIORITY, 0) // реальное время
            f.setInteger(MediaFormat.KEY_OPERATING_RATE, 60)
            codec.configure(f, surface, null, 0)
            codec.start()
            hardware = try {
                if (Build.VERSION.SDK_INT >= 29) codec.codecInfo.isHardwareAccelerated else !name.startsWith("OMX.google") && !name.startsWith("c2.android")
            } catch (_: Exception) {
                false
            }
            drain = thread(isDaemon = true, name = "video-out") { drainLoop() }
            feed = thread(isDaemon = true, name = "video-in") { feedLoop() }
        }

        /** Из потока чтения сети: не блокируется. */
        fun frame(data: ByteArray, len: Int, us: Long, key: Boolean) {
            if (waitKey) {
                if (!key) return
                waitKey = false
            }
            val it = Item(data.copyOf(len), us)
            if (!queue.offer(it)) {
                queue.clear()
                dropped++
                if (key) queue.offer(it) else waitKey = true
            }
        }

        private fun feedLoop() {
            while (running.get()) {
                val it = try {
                    queue.poll(100, java.util.concurrent.TimeUnit.MILLISECONDS)
                } catch (_: InterruptedException) {
                    break
                } ?: continue
                var i = -1
                while (running.get() && i < 0) {
                    i = try {
                        codec.dequeueInputBuffer(50_000)
                    } catch (_: Exception) {
                        return
                    }
                }
                if (i < 0) break
                try {
                    val buf = codec.getInputBuffer(i) ?: continue
                    buf.clear()
                    buf.put(it.data)
                    inTimes[it.us] = System.nanoTime()
                    codec.queueInputBuffer(i, 0, it.data.size, it.us, 0)
                } catch (_: Exception) {
                    return
                }
            }
        }

        private fun drainLoop() {
            val info = MediaCodec.BufferInfo()
            while (running.get()) {
                val o = try {
                    codec.dequeueOutputBuffer(info, 20_000)
                } catch (_: Exception) {
                    break
                }
                when {
                    o >= 0 -> {
                        inTimes.remove(info.presentationTimeUs)?.let { lag = (System.nanoTime() - it) / 1_000_000 }
                        try {
                            codec.releaseOutputBuffer(o, true) // сразу на экран, без ожидания метки времени
                        } catch (_: Exception) {
                        }
                        shown++
                        if (inTimes.size > 64) inTimes.clear()
                    }
                    o == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                        val f = codec.outputFormat
                        var cw = f.getInteger(MediaFormat.KEY_WIDTH)
                        var ch = f.getInteger(MediaFormat.KEY_HEIGHT)
                        if (f.containsKey("crop-right") && f.containsKey("crop-left")) cw = f.getInteger("crop-right") - f.getInteger("crop-left") + 1
                        if (f.containsKey("crop-bottom") && f.containsKey("crop-top")) ch = f.getInteger("crop-bottom") - f.getInteger("crop-top") + 1
                        if (cw != w || ch != h) {
                            w = cw
                            h = ch
                            emit(mapOf("t" to "size", "w" to cw, "h" to ch))
                        }
                    }
                }
            }
        }

        fun stats(): Map<String, Any?> {
            val now = System.nanoTime()
            val dt = (now - lastT) / 1e9
            if (dt > 0.2) {
                fps = (shown - lastShown) / dt
                lastShown = shown
                lastT = now
            }
            return mapOf("t" to "stats", "fps" to fps, "dropped" to dropped, "decoder" to name, "hw" to hardware, "lag" to lag, "frames" to shown)
        }

        fun release() {
            running.set(false)
            try {
                feed.join(1000)
                drain.join(1000)
            } catch (_: Exception) {
            }
            try {
                codec.stop()
            } catch (_: Exception) {
            }
            try {
                codec.release()
            } catch (_: Exception) {
            }
        }
    }

    /** AAC (ADTS) -> PCM -> AudioTrack. Если звук отстал больше чем на 250 мс (всплеск после затора), лишнее выбрасывается. */
    private class AudioOut private constructor(private val codec: MediaCodec, private val track: AudioTrack, private val rate: Int) {
        private val running = AtomicBoolean(true)
        private val drain: Thread = thread(isDaemon = true, name = "audio-out") { drainLoop() }
        private var written = 0L

        fun frame(data: ByteArray, len: Int, us: Long) {
            if (len <= 7) return
            val i = try {
                codec.dequeueInputBuffer(0) // сеть не ждёт звук: нет места - кадр пропадает
            } catch (_: Exception) {
                -1
            }
            if (i < 0) return
            val buf = codec.getInputBuffer(i) ?: return
            buf.clear()
            buf.put(data, 7, len - 7) // без ADTS-заголовка: параметры уже в csd-0
            codec.queueInputBuffer(i, 0, len - 7, us, 0)
        }

        private fun drainLoop() {
            val info = MediaCodec.BufferInfo()
            val pcm = ByteArray(1 shl 16)
            while (running.get()) {
                val o = try {
                    codec.dequeueOutputBuffer(info, 20_000)
                } catch (_: Exception) {
                    break
                }
                if (o < 0) continue
                val b = codec.getOutputBuffer(o)
                if (b != null && info.size > 0) {
                    val n = minOf(info.size, pcm.size)
                    b.position(info.offset)
                    b.get(pcm, 0, n)
                    val backlog = written - (track.playbackHeadPosition.toLong() and 0xFFFFFFFFL) // в отсчётах
                    if (backlog < rate / 4) {
                        track.write(pcm, 0, n)
                        written += n / 4
                    }
                }
                try {
                    codec.releaseOutputBuffer(o, false)
                } catch (_: Exception) {
                }
            }
        }

        fun release() {
            running.set(false)
            try {
                drain.join(1000)
            } catch (_: Exception) {
            }
            try {
                track.stop()
            } catch (_: Exception) {
            }
            try {
                track.release()
            } catch (_: Exception) {
            }
            try {
                codec.stop()
            } catch (_: Exception) {
            }
            try {
                codec.release()
            } catch (_: Exception) {
            }
        }

        companion object {
            private val RATES = intArrayOf(96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350)

            /** По заголовку первого кадра ADTS (7 байт) поднимает декодер и AudioTrack; не вышло - null (картинка пойдёт без звука). */
            fun create(d: ByteArray, len: Int): AudioOut? {
                try {
                    if (len < 7 || (d[0].toInt() and 0xFF) != 0xFF || (d[1].toInt() and 0xF0) != 0xF0) return null
                    val profile = ((d[2].toInt() shr 6) and 3) + 1
                    val idx = (d[2].toInt() shr 2) and 0xF
                    val ch = ((d[2].toInt() and 1) shl 2) or ((d[3].toInt() shr 6) and 3)
                    if (idx >= RATES.size || ch == 0) return null
                    val rate = RATES[idx]
                    val f = MediaFormat.createAudioFormat("audio/mp4a-latm", rate, ch)
                    val asc = ((profile shl 11) or (idx shl 7) or (ch shl 3))
                    f.setByteBuffer("csd-0", java.nio.ByteBuffer.wrap(byteArrayOf((asc shr 8).toByte(), asc.toByte())))
                    f.setInteger(MediaFormat.KEY_IS_ADTS, 0)
                    val codec = MediaCodec.createDecoderByType("audio/mp4a-latm")
                    codec.configure(f, null, null, 0)
                    codec.start()
                    val chMask = if (ch == 1) AudioFormat.CHANNEL_OUT_MONO else AudioFormat.CHANNEL_OUT_STEREO
                    val min = AudioTrack.getMinBufferSize(rate, chMask, AudioFormat.ENCODING_PCM_16BIT)
                    val size = maxOf(min, rate * 4 / 5) // около 200 мс
                    val attrs = AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).setContentType(AudioAttributes.CONTENT_TYPE_MOVIE).build()
                    val fmt = AudioFormat.Builder().setSampleRate(rate).setChannelMask(chMask).setEncoding(AudioFormat.ENCODING_PCM_16BIT).build()
                    val track = AudioTrack(attrs, fmt, size, AudioTrack.MODE_STREAM, AudioManager.AUDIO_SESSION_ID_GENERATE)
                    track.play()
                    return AudioOut(codec, track, rate)
                } catch (e: Exception) {
                    Log.w("NativeVideo", "звук не запущен: ${e.javaClass.simpleName}")
                    return null
                }
            }
        }
    }
}
