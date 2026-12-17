"""Транслирует экран ПК как H.264 (MPEG-TS по HTTP): http://<ip-пк>:8080/stream
Кодирует ffmpeg, только пока есть хотя бы один зритель. Отвечает на UDP-поиск от досок."""
import array, hashlib, json, math, os, queue, re, shutil, socket, subprocess, sys, threading, time, traceback, winreg
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlsplit

import pyaudiowpatch as pyaudio
try:
    import comtypes
    from pycaw.pycaw import AudioUtilities
except Exception:  # без pycaw звук идёт, но громкость ПК на доску не влияет
    comtypes = None
try:
    from procaudio import ProcessLoopback
except Exception:
    ProcessLoopback = None
try:
    import audioroute
except Exception:
    audioroute = None
import pystray
from PIL import Image

import admin  # окно программы и управление досками
import capsource  # что транслировать: монитор, область, окно
import fleet  # журнал событий
import host  # привязки досок, права, подписи (docs/PROTOCOL.md)
try:
    import inputctl  # управление мышью и клавиатурой с доски; нет модуля - /ctl/* отвечают 501
except Exception:
    inputctl = None

PORT = 8765
DISCOVERY_PORT = 41234  # тот же номер в app/lib/main.dart
BASE = getattr(sys, "_MEIPASS", os.path.dirname(os.path.abspath(__file__)))
# ffmpeg: внутри exe (отдельная сборка) или рядом с ним (установщик Veyon кладёт ffmpeg.exe Master в ту же папку)
FFMPEG = next((p for p in (os.path.join(BASE, "ffmpeg.exe"), os.path.join(os.path.dirname(os.path.abspath(sys.executable)), "ffmpeg.exe"))
               if os.path.exists(p)), os.path.join(BASE, "ffmpeg.exe"))
# уровни качества: (ширина, к/с, crf, макс. битрейт кбит/с). Сеть слабая - спускаемся вниз, наладилась - поднимаемся
LEVELS = [(1920, 25, 23, 6000), (1280, 25, 24, 3000), (960, 20, 26, 1500), (640, 15, 28, 700)]
LEVEL_NAMES = ["максимальное", "высокое", "среднее", "низкое"]
# shortcut: захват всего рабочего стола и кодирование на CPU; при нагрузке перейти на h264_nvenc/qsv
MUX = ["-muxdelay", "0", "-muxpreload", "0", "-flush_packets", "1",  # mpegts по умолчанию копит 0.7 с перед отправкой
       "-f", "mpegts", "-"]


grab = "ddagrab"  # Desktop Duplication (курсор не мерцает); если не стартует на этом ПК - переходим на gdigrab
source = capsource.load()  # что транслировать (окно программы, раздел «Трансляция»)
mons = capsource.monitors()


_tqs = None


def accepts_thread_queue_size():
    """В ffmpeg 9.1 -thread_queue_size перед входом стал параметром выхода: со звуком из канала кодер не стартует
    («cannot be applied to input url») и доска получает пустой поток. В 9.0 он работает. Проверяем один раз на своём ffmpeg."""
    global _tqs
    if _tqs is None:
        try:
            r = subprocess.run([FFMPEG, "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i", "anullsrc", "-thread_queue_size", "8",
                                "-f", "lavfi", "-i", "anullsrc", "-t", "0.01", "-f", "null", "-"],
                               capture_output=True, timeout=20, creationflags=subprocess.CREATE_NO_WINDOW)
            _tqs = r.returncode == 0
        except Exception:
            _tqs = False
        log("ffmpeg: -thread_queue_size " + ("принимается" if _tqs else "не принимается, кодер запускается без него"))
    return _tqs


def build_cmd(audio, level=0):
    """audio = (частота, каналы) звука с stdin или None, если звук недоступен."""
    w, fps, crf, kbps = LEVELS[level]
    cmd = [FFMPEG, "-hide_banner", "-loglevel", "error"]
    cmd += capsource.grab_args(source, mons, grab, fps)
    if audio:
        cmd += (["-thread_queue_size", "512"] if accepts_thread_queue_size() else []) + ["-f", "s16le", "-ar", str(audio[0]), "-ac", str(audio[1]), "-i", "-",
                "-map", "0:v", "-map", "1:a"]
    # ключевой кадр раз в секунду; буфер в секунду потока, иначе при движении картинка рассыпается на квадраты
    cmd += ["-vf", f"scale='min({w},iw)':-2", "-c:v", "libx264", "-preset", "ultrafast", "-tune", "zerolatency",
            "-pix_fmt", "yuv420p", "-g", str(fps), "-crf", str(crf), "-maxrate", f"{kbps}k", "-bufsize", f"{kbps}k"]
    return cmd + (["-c:a", "aac", "-b:a", "128k"] if audio else []) + MUX


LOG = os.path.join(os.environ.get("APPDATA", "."), "CaspianScreen", "log.txt")


LOG_MAX = 2 << 20  # больше - старый журнал уходит в log.txt.1 (общий предел ~4 МБ): флуд ошибками не забьёт диск


def log(msg):
    """Программа без окна: причины сбоев пишем в %APPDATA%\\ScreenCast\\log.txt."""
    try:
        os.makedirs(os.path.dirname(LOG), exist_ok=True)
        try:
            if os.path.getsize(LOG) > LOG_MAX:
                os.replace(LOG, LOG + ".1")
        except OSError:
            pass
        with open(LOG, "a", encoding="utf-8") as f:
            f.write(time.strftime("%Y-%m-%d %H:%M:%S ") + msg[:4000] + "\n")
    except OSError:
        pass


FLEET_KINDS = {"pair": "pair", "device": "key", "control": "cmd", "files": "cmd", "security": "warn"}  # вид -> вид в журнале окна


def host_log(kind, text):
    log(f"[{kind}] {text}")
    if kind in FLEET_KINDS:  # неудачные подписи (auth) - только в файл: журнал окна не для шума
        try:
            fleet.log(FLEET_KINDS[kind], text)
        except Exception:
            pass


HOST = host.Host(log=host_log, name=lambda: get_name(), acl=__name__ == "__main__")
lock = threading.Lock()
clients = set()  # Viewer на каждого зрителя
proc = None
level = 0  # текущий уровень качества
fixed = None  # уровень, выбранный вручную в окне «Транслировать»; None - подстраивается под сеть (adapt)
sound = True  # звук в трансляцию; выключен - кодер стартует без звука (и колонки ПК не глушатся)
paused = False  # пауза: кодер работает, но зрителям ничего не отправляется (ни кадров, ни звука)
NULL_TS = b"\x47\x1f\xff\x10" + b"\xff" * 184  # пустой TS-пакет (PID 0x1FFF): держит соединение на паузе, декодеры его игнорируют
drops = []  # моменты, когда зритель не успевал принимать
audio_pids = {0x101}  # PID звука из PMT (ffmpeg по умолчанию 0x101)
psi = {}  # последние пакеты PAT (pid 0) и PMT (pid 0x1000, так пишет ffmpeg): без них декодер не поймёт поток, начатый с середины


class Viewer:
    def __init__(self, dev=None):
        self.dev = dev  # dev_id привязанной доски, которой отдаётся поток
        self.q = queue.Queue()
        self.size = 0  # байт в очереди; больше ~1.5 с потока копить нельзя - это и есть задержка (считается под lock)
        self.skip = True  # ждём ключевой кадр: поток с середины GOP декодер показывает мусором
        self.t0 = time.time()  # когда подключилась доска
        self.sent = 0  # байт реально записано в сокет (для битрейта в окне)
        self.rate = (self.t0, 0, 0)  # (время, байт, кбит/с): прошлый замер битрейта


def key_at(data):
    """Смещение TS-пакета, с которого начинается ключевой кадр видео (в ffmpeg это RAI + PCR в adaptation field), иначе -1."""
    for i in range(0, len(data), 188):
        if data[i + 3] & 0x20 and data[i + 4] > 0 and data[i + 5] & 0x50 == 0x50:
            return i
    return -1


def push(v, item):
    """Кладёт кусок зрителю. Не успевает - выбрасываем всё накопленное и ждём ключевой кадр: лучше мигнуть, чем отставать на секунды."""
    if item is not None and v.skip:
        i = key_at(item)
        if i < 0:
            return
        item, v.skip = psi.get(0, b"") + psi.get(0x1000, b"") + item[i:], False
    n = len(item) if item else 0
    if v.size + n > LEVELS[level][3] * 1000 // 8 * 3 // 2:
        try:
            while True:
                v.q.get_nowait()
        except queue.Empty:
            pass
        v.size = 0
        if item is not None:
            v.skip = True
            drops.append(time.monotonic())
            log("зритель не успевает принимать (сеть/Wi-Fi), сброс до ключевого кадра")
            push(v, item)
            return
    v.q.put_nowait(item)
    v.size += n


def pump(p):
    buf, got = b"", False
    while True:
        chunk = p.stdout.read1(32768)
        if not chunk:
            break
        got = True
        buf += chunk
        n = len(buf) // 188 * 188  # отдаём только целые TS-пакеты, чтобы пропуск не ломал разбор
        out, buf = buf[:n], buf[n:]
        for i in range(0, n, 188):
            pid = (out[i + 1] & 0x1F) << 8 | out[i + 2]
            if pid in (0, 0x1000):
                psi[pid] = out[i:i + 188]
                if pid == 0x1000:
                    audio_pids.update(host.ts_audio_pids(psi[pid]))
        with lock:
            if not paused:  # на паузе кадры и звук выбрасываются: наружу ничего не уходит
                for v in clients:
                    push(v, out)
    with lock:
        global proc, grab
        if proc is p:
            if not got and grab == "ddagrab":
                grab = "gdigrab"
                log("ddagrab не запустился на этом ПК, перехожу на gdigrab (курсор может мерцать)")
            proc = None
            for v in clients:
                push(v, None)  # сообщаем зрителям, что кодер умер: пусть переподключаются


def housekeeping():
    """Раз в секунду: просроченные доски, зависшее управление (нет сигналов > 5 с - отпустить кнопки и клавиши)."""
    while True:
        time.sleep(1)
        try:
            HOST.sweep()
        except Exception:
            log("sweep:\n" + traceback.format_exc())


UP_AFTER = 60  # секунд без сбоев до попытки поднять качество; после неудачной попытки удваивается (до 10 мин)


def adapt():
    """Следит за сбросами у зрителей: сеть не тянет - качество вниз, долго всё ровно - пробуем вверх."""
    global level, proc
    up_after, changed, last_up = UP_AFTER, time.monotonic(), 0
    while True:
        time.sleep(1)
        now = time.monotonic()
        with lock:
            if proc is None or not clients or fixed is not None:  # качество выбрано вручную - не подстраиваем
                drops.clear()
                continue
            recent = [t for t in drops if now - t < 20]
            drops[:] = recent
            new = level
            if len(recent) >= 3 and level < len(LEVELS) - 1:
                new = level + 1
                if now - last_up < 60:  # подняли и тут же опять не тянет: в следующий раз ждём дольше
                    up_after = min(up_after * 2, 600)
            elif level > 0 and now - max(changed, recent[-1] if recent else 0) > up_after:
                new, last_up = level - 1, now
                if new == 0:
                    up_after = UP_AFTER
            if new != level:
                log(f"качество: {LEVEL_NAMES[level]} -> {LEVEL_NAMES[new]}")
                level, changed = new, now
                drops.clear()
                stop_encoder()
                for v in clients:  # зрители переподключатся и получат поток с новыми настройками
                    push(v, None)


KEEP_FILE = os.path.join(os.environ.get("APPDATA", "."), "CaspianScreen", "keep_pc_sound")  # файл есть - звук ПК не глушим
MUTED_FLAG = os.path.join(os.environ.get("APPDATA", "."), "CaspianScreen", "muted.flag")  # мы заглушили ПК; внутри прежнее состояние
mute_users = 0  # сколько потоков звука сейчас держат ПК заглушённым (при перезапуске кодера их на миг два)


def endpoint():
    comtypes.CoInitialize()
    return AudioUtilities.GetSpeakers().EndpointVolume


def pc_mute_acquire(ep):
    """Глушит колонки ПК на время трансляции: иначе звук звучит и на ПК, и на доске с задержкой, как эхо."""
    global mute_users
    with lock:
        if mute_users == 0 and not os.path.exists(MUTED_FLAG):
            os.makedirs(os.path.dirname(MUTED_FLAG), exist_ok=True)
            with open(MUTED_FLAG, "w") as f:
                f.write(str(int(ep.GetMute())))
        mute_users += 1
    ep.SetMute(1, None)


def pc_mute_release():
    global mute_users
    with lock:
        mute_users = max(0, mute_users - 1)
        if mute_users:
            return
    restore_pc_sound()


def restore_pc_sound():
    """Возвращает звук ПК, как был до трансляции. Вызывается при остановке, выходе и старте (если прошлый запуск убили)."""
    try:
        with open(MUTED_FLAG) as f:
            prev = int(f.read().strip() or 0)
        endpoint().SetMute(prev, None)
        os.remove(MUTED_FLAG)
    except FileNotFoundError:
        pass
    except Exception as e:
        log(f"не удалось вернуть звук ПК: {e}")


ROUTE_FLAG = os.path.join(os.environ.get("APPDATA", "."), "CaspianScreen", "route.flag")  # id устройства вывода, которое было до переключения на кабель
route_lock = threading.Lock()
route_users = 0


def route_acquire():
    """Если установлен VB-Cable, на время трансляции делает его устройством вывода: на ПК тишина, ползунок громкости работает.
    Возвращает True, если переключили (потом надо вызвать route_release)."""
    global route_users
    if not audioroute or os.path.exists(KEEP_FILE):
        return False
    try:
        with route_lock:
            cable = audioroute.find_cable()
            if not cable:
                return False
            if route_users == 0:
                prev = audioroute.default_id()
                if prev != cable.id and not os.path.exists(ROUTE_FLAG):
                    os.makedirs(os.path.dirname(ROUTE_FLAG), exist_ok=True)
                    with open(ROUTE_FLAG, "w") as f:
                        f.write(prev)
                audioroute.set_default(cable.id)
            route_users += 1
            return True
    except Exception as e:
        log(f"не удалось переключить вывод на VB-Cable: {e}")
        return False


def route_release():
    global route_users
    with route_lock:
        route_users = max(0, route_users - 1)
        if route_users:
            return
    restore_route()


def restore_route():
    """Возвращает прежнее устройство вывода. Вызывается при остановке, выходе и старте (если прошлый запуск убили)."""
    try:
        with open(ROUTE_FLAG) as f:
            prev = f.read().strip()
    except FileNotFoundError:
        return
    try:
        audioroute.set_default(prev)
    except Exception as e:
        log(f"не удалось вернуть устройство вывода: {e}")  # например, его отключили; Windows выберет другое сама
    try:
        os.remove(ROUTE_FLAG)
    except OSError:
        pass


def loopback_follows_volume(pa, ep, out_name, buf, bl):
    """Проверка тоном в виртуальный кабель (его никто не слышит): зависит ли снимаемый звук от ползунка громкости.
    У разных драйверов по-разному; если зависит, наш пересчёт громкости дал бы двойное ослабление."""
    out = next((d for d in (pa.get_device_info_by_index(i) for i in range(pa.get_device_count()))
                if d["maxOutputChannels"] > 0 and d["name"].startswith(out_name)
                and pa.get_host_api_info_by_index(d["hostApi"])["name"] == "Windows WASAPI"), None)
    if not out:
        return False
    vol, mute = ep.GetMasterVolumeLevelScalar(), ep.GetMute()
    try:
        ep.SetMute(0, None)
        ep.SetMasterVolumeLevelScalar(0.5, None)
        time.sleep(0.15)
        g = 10 ** (ep.GetMasterVolumeLevel() / 20)
        r = int(out["defaultSampleRate"])
        mono = [int(12000 * math.sin(2 * math.pi * 440 * i / r)) for i in range(r * 3 // 10)]
        tone = array.array("h", [x for v in mono for x in (v, v)]).tobytes()
        with bl:
            buf.clear()
        o = pa.open(format=pyaudio.paInt16, channels=2, rate=r, output=True, output_device_index=out["index"])
        o.write(tone)
        time.sleep(0.2)
        o.close()
        with bl:
            data = bytes(buf)
            buf.clear()
        peak = max(map(abs, array.array("h", data)), default=0)
    finally:
        ep.SetMasterVolumeLevelScalar(vol, None)
        ep.SetMute(mute, None)
    log(f"проверка тоном: пик {peak} из 12000, ослабление ползунка {g:.2f}")
    return peak > 200 and peak / 12000 < (1 + g) / 2


def procaudio_rate():
    import procaudio
    return procaudio.RATE


def feed_audio(p, dev, pl=None, buf=None, bl=None, cable=False):
    """Системный звук (WASAPI loopback) -> stdin ffmpeg. Когда ПК молчит, Windows не отдаёт данных, а ffmpeg
    без звука встанет и остановит видео, поэтому паузы заполняем тишиной по часам."""
    if pl:  # звук приложений: уже идёт в buf
        pa, rate, ch = None, procaudio_rate(), 2
    else:
        pa = pyaudio.PyAudio()  # создаём здесь же: PortAudio привязан к COM потока, с другим потоком захват молча не отдаёт данных
        rate, ch = int(dev["defaultSampleRate"]), dev["maxInputChannels"]
        buf, bl = bytearray(), threading.Lock()
    frame = 2 * ch
    ep = None  # громкость и "без звука" Windows: loopback отдаёт звук до регулятора, поэтому применяем их сами
    try:
        comtypes.CoInitialize()
        ep = AudioUtilities.GetSpeakers().EndpointVolume
    except Exception as e:
        log(f"громкость ПК недоступна, звук на доске не зависит от неё: {e}")
    muting = False
    if pl and ep and not os.path.exists(KEEP_FILE):
        try:
            pc_mute_acquire(ep)
            muting = True
        except Exception as e:
            log(f"не удалось заглушить звук ПК: {e}")
    gain, gain_t, follow = 1.0, 0.0, True  # follow: пересчитывать ли громкость Windows самим (если loopback берётся до регулятора)

    def cb(data, frames, t, status):
        with bl:
            buf.extend(data)
        return None, pyaudio.paContinue

    st = None  # если захват не откроется, ffmpeg всё равно ждёт звук на stdin: без тишины видео встанет
    for attempt in range(0 if pl else 5):  # сразу после остановки прошлой трансляции устройство бывает ещё занято (-9999)
        try:
            st = pa.open(format=pyaudio.paInt16, channels=ch, rate=rate, input=True, input_device_index=dev["index"],
                         frames_per_buffer=rate // 50, stream_callback=cb)
            break
        except Exception as e:
            if attempt == 4:
                log(f"не открылся захват звука, будет тишина: {e}")
            time.sleep(0.4)
    if cable and st and ep:
        try:
            follow = not loopback_follows_volume(pa, ep, audioroute.CABLE, buf, bl)
            log("громкость кабеля: " + ("считаем сами" if follow else "уже учтена в звуке"))
        except Exception as e:
            log(f"проверка громкости кабеля не удалась: {e}")
    t0, sent = time.monotonic(), 0  # sent - сколько кадров звука уже отдано
    try:
        while p.poll() is None:
            time.sleep(0.02)
            with bl:
                chunk = bytes(buf)
                buf.clear()
            if not chunk and (time.monotonic() - t0) * rate - sent > rate // 10:
                chunk = bytes((int((time.monotonic() - t0) * rate) - sent) * frame)
            if ep and follow and time.monotonic() - gain_t > 0.1:
                gain_t = time.monotonic()
                try:
                    if muting and not ep.GetMute():
                        ep.SetMute(1, None)  # клавиши громкости снимают "без звука": возвращаем, но громкость на доске меняется
                    # при заглушённом ПК "без звука" Windows - наше, поэтому на доске учитываем только положение ползунка
                    gain = 0.0 if (ep.GetMute() and not muting) else 10 ** (ep.GetMasterVolumeLevel() / 20)
                except Exception:
                    gain = 1.0
            if chunk and gain < 0.999:
                chunk = array.array("h", [int(x * gain) for x in array.array("h", chunk)]).tobytes()
            if chunk:
                p.stdin.write(chunk)
                p.stdin.flush()
                sent += len(chunk) // frame
    except (OSError, ValueError):
        pass  # ffmpeg завершён
    finally:
        if st:
            st.close()
        if pa:
            pa.terminate()
        if pl:
            pl.stop()
        if muting:
            pc_mute_release()
        if cable:
            route_release()


def start_encoder():  # вызывать под lock
    global proc
    if proc is None:
        buf, bl, pl, dev = bytearray(), threading.Lock(), None, None
        routed = route_acquire() if sound else False  # VB-Cable установлен: звук ПК уходит в него

        def on_data(b):
            with bl:
                buf.extend(b)

        # звук приложений до устройства вывода: не зависит от его громкости, поэтому колонки ПК можно глушить
        if ProcessLoopback and sound:
            pl = ProcessLoopback(os.getpid(), on_data)
            if not pl.ok:
                log(f"захват звука приложений недоступен (нужна Windows 11 или Windows 10 от 20348): {pl.error}")
                pl.stop()
                pl = None
        if pl:
            audio = (procaudio_rate(), 2)
        elif sound:  # запасной вариант: звук устройства вывода; он глохнет вместе с его громкостью, поэтому ПК не глушим
            try:
                pa = pyaudio.PyAudio()
                try:
                    dev = pa.get_default_wasapi_loopback()  # shortcut: устройство вывода берётся при старте кодера; смена колонок - после перезапуска трансляции
                    if routed:
                        dev = next((d for d in pa.get_loopback_device_info_generator() if d["name"].startswith(audioroute.CABLE)), dev)
                finally:
                    pa.terminate()
            except Exception as e:
                log(f"звук недоступен, идёт только картинка: {e}")
            audio = (int(dev["defaultSampleRate"]), dev["maxInputChannels"]) if dev else None
        else:
            audio = None  # звук выключен в окне «Транслировать»
        log(f"запуск ffmpeg, качество {LEVEL_NAMES[level]}, захват {grab}" + (", вывод на VB-Cable" if routed else "") +
            (", звук приложений" if pl else f", звук устройства ({dev['name']})" if dev else ", без звука"))
        proc = subprocess.Popen(build_cmd(audio, level), stdin=subprocess.PIPE if audio else subprocess.DEVNULL,
                                stdout=subprocess.PIPE, stderr=open(LOG, "ab"),
                                creationflags=subprocess.CREATE_NO_WINDOW)  # ошибки ffmpeg тоже в журнал
        threading.Thread(target=pump, args=(proc,), daemon=True).start()
        if audio:
            threading.Thread(target=feed_audio, args=(proc, dev, pl, buf, bl, routed), daemon=True).start()
        elif routed:
            route_release()


def stop_encoder():  # вызывать под lock
    global proc
    if proc is not None:
        proc.terminate()
        proc = None


def restart():  # вызывать под lock: кодер перезапустится, когда зрители переподключатся
    stop_encoder()
    for v in clients:
        push(v, None)


def close_viewer(v, conn):
    """Немедленно обрывает поток зрителя (отзыв, блок, смена прав)."""
    with lock:
        try:
            while True:
                v.q.get_nowait()
        except queue.Empty:
            pass
        v.size = 0
        v.q.put_nowait(None)
    try:
        conn.shutdown(socket.SHUT_RDWR)
    except OSError:
        pass


def window_rect(title):
    """Прямоугольник окна по заголовку в пикселях виртуального экрана или None."""
    try:
        from ctypes import windll, wintypes
        h = windll.user32.FindWindowW(None, title)
        r = wintypes.RECT()
        if h and windll.user32.GetWindowRect(h, r) and r.right > r.left and r.bottom > r.top:
            return {"x": r.left, "y": r.top, "w": r.right - r.left, "h": r.bottom - r.top}
    except Exception:
        pass
    return None


def source_rect():
    """Транслируемая область в пикселях виртуального экрана Windows (для /ctl/open): считаем сами, доске не верим."""
    ms = capsource.monitors()
    src = source
    m = ms[min(src["monitor"], len(ms) - 1)]
    if src["mode"] == "area":
        return {"x": m["x"] + src["x"], "y": m["y"] + src["y"], "w": src["w"], "h": src["h"]}
    if src["mode"] == "window":
        r = window_rect(src["window"])
        if r:
            return r
        m = ms[0]  # окно не нашлось: основной монитор
    return {"x": m["x"], "y": m["y"], "w": m["w"], "h": m["h"]}


ctl_dev = None  # Controller (inputctl): создаётся при первом /ctl/open


MAX_CONN_IP = 16  # одновременных соединений с одного IP (поток + опрос + файл у одной доски - единицы)


class Srv(ThreadingHTTPServer):
    """Очередь побольше и лимит соединений на IP: пустые и медленные соединения не должны занять все потоки."""
    request_queue_size = 64

    def __init__(self, *a, **k):
        self.per_ip, self.per_lock = {}, threading.Lock()
        super().__init__(*a, **k)

    def verify_request(self, request, client_address):
        ip = client_address[0]
        with self.per_lock:
            over = self.per_ip.get(ip, 0) >= MAX_CONN_IP
            if not over:
                self.per_ip[ip] = self.per_ip.get(ip, 0) + 1
        if over:
            try:
                request.settimeout(1)
                request.sendall(b"HTTP/1.0 429 Too Many Requests\r\nRetry-After: 5\r\nContent-Length: 0\r\n\r\n")
            except OSError:
                pass
            return False
        return True

    def process_request_thread(self, request, client_address):
        try:
            super().process_request_thread(request, client_address)
        finally:
            with self.per_lock:
                n = self.per_ip.get(client_address[0], 1) - 1
                if n > 0:
                    self.per_ip[client_address[0]] = n
                else:
                    self.per_ip.pop(client_address[0], None)


class _Counted:
    """rfile, считающий прочитанные из тела байты (заголовки читаются через readline и не считаются)."""
    def __init__(self, f):
        self.f, self.n = f, 0

    def read(self, n=-1):
        b = self.f.read(n)
        self.n += len(b)
        return b

    def __getattr__(self, k):
        return getattr(self.f, k)


DRAIN_BYTES, DRAIN_SECS = 16 << 20, 3  # сколько непрочитанного тела отказанного запроса сливаем перед закрытием


class H(BaseHTTPRequestHandler):
    timeout = 10  # без байта 10 с - соединение закрывается (setup() ставит его на сокет); долгие приёмы продлевают после подписи

    def log_message(self, *a):
        pass

    def setup(self):
        super().setup()
        self.rfile = _Counted(self.rfile)

    def drain(self):
        """Отказ дан до чтения тела: без этого закрытие сокета с непрочитанными данными шлёт клиенту RST, и он не видит причину.
        Сливаем остаток тела, но не дольше DRAIN_SECS и не больше DRAIN_BYTES (неподписанный клиент не держит поток)."""
        try:
            left = min(int(self.headers.get("Content-Length") or 0) - self.rfile.n, DRAIN_BYTES)
            end = time.monotonic() + DRAIN_SECS
            while left > 0 and (t := end - time.monotonic()) > 0:
                self.connection.settimeout(t)
                b = self.rfile.read(min(left, 65536))
                if not b:
                    break  # EOF
                left -= len(b)
        except (OSError, ValueError):
            pass

    # --- ответы ---
    def reply(self, code, body=b"", ctype="text/plain; charset=utf-8"):
        body = body.encode() if isinstance(body, str) else body
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Connection", "close")
        if code == 429:
            self.send_header("Retry-After", "60")
        self.end_headers()
        self.wfile.write(body)

    def json(self, obj, code=200):
        self.reply(code, json.dumps(obj, ensure_ascii=False), "application/json; charset=utf-8")

    def clen(self, limit):
        """Content-Length с проверкой предела - до чтения тела и до подписи."""
        try:
            n = int(self.headers.get("Content-Length", ""))
        except ValueError:
            raise host.Deny(400, "no length") from None
        if not 0 <= n <= limit:
            raise host.Deny(413, "too large")
        return n

    def body(self, limit):
        return self.rfile.read(self.clen(limit))

    def pair_gate(self):
        """/pair/*: без открытого окна сопряжения тело даже не читаем."""
        HOST.check_ip(self.client_address[0])
        if not HOST.pairing_open():
            raise host.Deny(403, "pairing off")

    def jbody(self, raw):
        try:
            d = json.loads(raw or b"{}")
        except (ValueError, RecursionError):  # `[`*30000 - не 500
            raise host.Deny(400, "bad json") from None
        if not isinstance(d, dict):
            raise host.Deny(400, "bad json")
        return d

    def auth(self, u, perm=None, body=None):
        """Подпись, одноразовый номер, адрес `a`, право (PROTOCOL §2). body - функция, читающая тело, если оно в подписи (bh):
        зовётся только после верной подписи по query."""
        return HOST.check(u.path, host.parse_query(u.query), self.client_address[0], perm, body, self.connection.getsockname())

    def handle_one(self, route):
        try:
            route(urlsplit(self.path))
        except host.Deny as e:
            try:
                self.reply(e.code, e.text)
                self.drain()
            except OSError:
                pass
        except (OSError, queue.Empty):
            pass
        except Exception:
            log("ошибка запроса:\n" + traceback.format_exc())
            try:
                self.reply(500, "error")
            except OSError:
                pass

    def do_GET(self):
        if self.path.startswith("/update/"):
            return self.update()
        self.handle_one(self.get)

    def do_POST(self):
        self.handle_one(self.post)

    # --- GET ---
    def get(self, u):
        if u.path == "/host/info":
            return self.info(u)
        if u.path == "/stream":
            return self.stream(u)
        self.auth(u)  # аноним получит 403 unknown device, привязанный - 404
        self.reply(404, "not found")

    def info(self, u):
        dev = self.auth(u)
        q = host.parse_query(u.query)
        if not re.fullmatch(r"[0-9a-f]{32}", q.get("c", "")):  # §2а: без случайного c доска не сможет проверить, что отвечает её ПК
            raise host.Deny(400, "bad c")
        with lock:
            streaming = proc is not None
        self.json({"host_id": HOST.host_id, "name": get_name(), "version": admin.VERSION, "proto": host.PROTO,
                   "perms": dev["perms"], "expires": dev["expires"], "blocked": False, "streaming": streaming,
                   "control_free": HOST.control_free(), "x": HOST.mutual_x(dev["dev_id"], q["c"], q["a"]),
                   "features": ["view", "audio", "files_put"] + (["control"] if inputctl else [])})

    def stream(self, u):
        global paused
        dev = self.auth(u, "view")
        v = Viewer(dev["dev_id"])
        conn = self.connection
        # маленький буфер отправки: иначе ОС копит мегабайты в сокете и картинка отстаёт на секунды
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        conn.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 131072)
        conn.settimeout(10)  # доска свернула приложение и не читает: через 10 с отключаем, иначе её очередь вечно считается сбоями сети
        tok = HOST.register(v.dev, "view", lambda: close_viewer(v, conn))
        with lock:
            clients.add(v)
            start_encoder()
        try:
            self.send_response(200)
            self.send_header("Content-Type", "video/MP2T")
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            last = time.monotonic()
            while True:
                try:
                    chunk = v.q.get(timeout=2)
                    last = time.monotonic()
                except queue.Empty:
                    if paused:
                        self.wfile.write(NULL_TS)  # пауза: соединение живо, картинка стоит
                        last = time.monotonic()
                    elif time.monotonic() - last > 10:
                        break  # кодер молчит 10 с
                    continue
                if chunk is None:
                    break
                with lock:
                    v.size -= len(chunk)
                if not HOST.allowed(v.dev, "audio"):
                    chunk = host.ts_strip(chunk, audio_pids)  # без права audio звук не уходит
                self.wfile.write(chunk)
                v.sent += len(chunk)
        except OSError:
            pass
        finally:
            HOST.unregister(tok)
            with lock:
                clients.discard(v)
                if not clients:
                    stop_encoder()
                    paused = False  # пауза не должна пережить трансляцию

    # --- POST ---
    def post(self, u):
        p = u.path
        if p in ("/pair/begin", "/pair/finish"):
            self.clen(8192)
            self.pair_gate()
            data = self.jbody(self.body(8192))
            return self.json((HOST.pair_begin if p == "/pair/begin" else HOST.pair_finish)(data, self.client_address[0]))
        if p == "/files/put":
            self.clen(host.MAX_FILE)
            dev = self.auth(u, "files_put")
            q = host.parse_query(u.query)
            if self.headers.get("Content-Length") != q.get("size"):
                raise host.Deny(400, "size mismatch")
            self.connection.settimeout(30)  # подписано: долгая загрузка допустима, пока байты идут
            return self.json({"ok": True, "name": HOST.put_file(dev, self.rfile, q)})
        if p in ("/ctl/open", "/ctl/events", "/ctl/close"):
            n, box = self.clen(65536), []

            def read():  # тело читаем только после проверки подписи по query
                box.append(self.rfile.read(n))
                return hashlib.sha256(box[0]).hexdigest()
            dev = self.auth(u, "control", read)
            raw = box[0]
            if inputctl is None:
                raise host.Deny(501, "control unavailable")
            return self.ctl(p, dev, self.jbody(raw))
        self.auth(u)
        self.reply(404, "not found")

    def ctl(self, p, dev, data):
        global ctl_dev
        d, session = dev["dev_id"], str(data.get("session", ""))[:64]
        if not session:
            raise host.Deny(400, "no session")
        if p == "/ctl/open":
            if ctl_dev is None:
                ctl_dev = inputctl.Controller()
            c = ctl_dev
            HOST.ctl_begin(d, session, lambda why: c.close())
            try:
                c.open(source_rect())
            except Exception:
                HOST.ctl_end(d, session, "ошибка запуска")
                raise host.Deny(400, "bad source") from None
            return self.json({"ok": True, "session": session})
        if p == "/ctl/close":
            HOST.ctl_end(d, session, "закрыт доской")
            return self.json({"ok": True})
        HOST.throttle(d)
        if not HOST.ctl_touch(d, session):
            raise host.Deny(409, "no session")
        events = data.get("events")
        self.json({"ok": True, "applied": ctl_dev.apply(events) if isinstance(events, list) else 0})


def announce(s, port):
    while True:
        try:
            data, addr = s.recvfrom(64)
            if data == b"SCREENCAST?":
                s.sendto(b"SCREENCAST:%d:%s" % (port, get_name().encode()), addr)
            elif data == b"SCREENCAST2?":  # PROTOCOL §4: доска ищет только привязанные ПК по host_id
                flags = "p" if HOST.pairing_open() else ""
                s.sendto(f"CSHOST2:{port}:{HOST.host_id}:{flags}:{get_name()}".encode(), addr)
        except OSError:
            pass  # Windows кидает ConnectionReset, если доска исчезла до ответа


def lan_ip():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("10.255.255.255", 1))  # пакет не отправляется, просто выбирает интерфейс
        return s.getsockname()[0]
    except OSError:
        pass  # нет маршрута: локальная сеть без шлюза и интернета - берём адрес из списка
    finally:
        s.close()
    try:
        ips = [ip for *_, (ip, _) in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET)
               if not ip.startswith(("127.", "169.254."))]
        # 172.16-31 обычно у виртуальных адаптеров (WSL, Hyper-V, Docker): сети 192.168 и 10 вероятнее настоящие
        ips.sort(key=lambda ip: 0 if ip.startswith("192.168.") else 1 if ip.startswith("10.") else 2)
        if ips:
            return ips[0]
    except OSError:
        pass
    return "127.0.0.1"


NAME_FILE = os.path.join(os.environ.get("APPDATA", "."), "CaspianScreen", "name.txt")


def get_name():
    """Имя ПК, которое видят доски: из name.txt, иначе имя компьютера Windows."""
    try:
        with open(NAME_FILE, encoding="utf-8") as f:
            return f.read().strip()[:40] or socket.gethostname()
    except OSError:
        return socket.gethostname()


def set_name(v):
    v = str(v).strip()[:40]
    if not v:
        raise ValueError("Введите имя ПК")
    os.makedirs(os.path.dirname(NAME_FILE), exist_ok=True)
    with open(NAME_FILE, "w", encoding="utf-8") as f:
        f.write(v)


RUN_KEY = r"Software\Microsoft\Windows\CurrentVersion\Run"
# --hidden: при входе в Windows окно не открываем, только трансляция и значок в трее
LAUNCH = (f'"{sys.executable}"' if getattr(sys, "frozen", False) else f'"{sys.executable}" "{os.path.abspath(__file__)}"') + " --hidden"


def autostart_on():
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY) as k:
            return winreg.QueryValueEx(k, "CaspianScreen")[0] in (LAUNCH, LAUNCH.removesuffix(" --hidden"))  # и запись прошлых версий
    except OSError:
        return False


def set_autostart(on):
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY, 0, winreg.KEY_SET_VALUE) as k:
        if on:
            winreg.SetValueEx(k, "CaspianScreen", 0, winreg.REG_SZ, LAUNCH)
        elif autostart_on():
            winreg.DeleteValue(k, "CaspianScreen")


def set_mute_pc(on):
    if on:
        if os.path.exists(KEEP_FILE):
            os.remove(KEEP_FILE)
    else:
        os.makedirs(os.path.dirname(KEEP_FILE), exist_ok=True)
        open(KEEP_FILE, "w").close()


def quit_app(*_):
    with lock:
        stop_encoder()
    restore_pc_sound()
    if audioroute:
        restore_route()
    os._exit(0)


def _serve_apk(h):
    """Обновление приложения на досках: доска по команде админа скачивает APK, лежащий рядом с exe.
    Отдаём только эти два файла; Android всё равно поставит APK, только если он подписан тем же ключом."""
    name = h.path[len("/update/"):]
    path = os.path.join(admin.EXE_DIR, name)
    if name not in admin.APKS.values() or not os.path.isfile(path):
        h.send_response(404)
        h.end_headers()
        return
    h.send_response(200)
    h.send_header("Content-Type", "application/vnd.android.package-archive")
    h.send_header("Content-Length", str(os.path.getsize(path)))
    h.end_headers()
    with open(path, "rb") as f:
        shutil.copyfileobj(f, h.wfile)


H.update = _serve_apk


class Stream:
    """Трансляция для окна программы (admin.py): то, что раньше было в меню трея."""
    def __init__(self, port):
        self.port = port

    def state(self):
        ip = lan_ip()  # каждый раз заново: сеть могла смениться после запуска
        with lock:
            viewers, live = len(clients), proc is not None
        return {"address": ip + (f":{self.port}" if self.port != PORT else ""),  # формат поля ручного ввода на доске
                "ip": ip, "port": self.port, "name": get_name(), "viewers": viewers, "live": live,
                "quality": LEVEL_NAMES[level], "mute_pc": not os.path.exists(KEEP_FILE), "autostart": autostart_on(),
                "source": source, "source_label": capsource.label(source, mons),
                "level": level, "fixed": fixed, "sound": sound, "paused": paused, "cursor": source.get("cursor", True),
                "levels": [{"name": LEVEL_NAMES[i], "width": w, "fps": fps, "kbps": kbps} for i, (w, fps, _, kbps) in enumerate(LEVELS)]}

    def viewers(self):
        """Подключённые сейчас привязанные доски: [{dev_id, since, kbps, links}]. kbps - реально записано в сокет за последние секунды."""
        now = time.time()
        with lock:
            vs = [v for v in clients if v.dev]
        out = {}
        for v in vs:
            t, b, kb = v.rate
            if now - t >= 1.5:  # не чаще раза в 1.5 с: на коротком окне битрейт прыгает
                kb = round((v.sent - b) * 8 / 1000 / (now - t))
                v.rate = (now, v.sent, kb)
            o = out.setdefault(v.dev, {"dev_id": v.dev, "since": v.t0, "kbps": 0, "links": 0})
            o["since"], o["kbps"], o["links"] = min(o["since"], v.t0), o["kbps"] + kb, o["links"] + 1
        return list(out.values())

    def sources(self):
        global mons
        mons = capsource.monitors()  # мониторы могли подключить или отключить
        return {"monitors": [{"label": f"Монитор {i + 1}" + (" (основной)" if m["primary"] else "") + f", {m['w']}×{m['h']}",
                              "w": m["w"], "h": m["h"]} for i, m in enumerate(mons)],
                "windows": capsource.windows(), "source": source}

    def set(self, body):
        global source, fixed, level, sound, paused
        if "name" in body:
            set_name(body["name"])
        if "mute_pc" in body:
            set_mute_pc(bool(body["mute_pc"]))
        if "autostart" in body:
            set_autostart(bool(body["autostart"]))
        if "source" in body:
            src = dict(body["source"])
            src.setdefault("cursor", source.get("cursor", True))  # старое окно курсор не присылает: не сбрасываем его выбор
            new = capsource.validate(src, mons)
            capsource.save(new)
            with lock:
                source = new
                restart()  # зрители переподключатся и получат новый источник
            log(f"источник трансляции: {capsource.label(new, mons)}")
        if "cursor" in body and bool(body["cursor"]) != source.get("cursor", True):
            new = dict(source, cursor=bool(body["cursor"]))
            capsource.save(new)
            with lock:
                source = new
                restart()
        if "quality" in body:  # "auto" или номер уровня из LEVELS
            q = body["quality"]
            if q != "auto" and not (isinstance(q, int) and not isinstance(q, bool) and 0 <= q < len(LEVELS)):
                raise ValueError("Неизвестный уровень качества.")
            with lock:
                fixed = None if q == "auto" else q
                if fixed is not None and fixed != level:
                    level = fixed
                    drops.clear()
                    restart()
            log("качество: " + ("авто" if q == "auto" else LEVEL_NAMES[q] + " (выбрано вручную)"))
        if "sound" in body and bool(body["sound"]) != sound:
            with lock:
                sound = bool(body["sound"])
                restart()
            log("звук в трансляции " + ("включён" if sound else "выключен"))
        if "paused" in body and bool(body["paused"]) != paused:
            with lock:
                paused = bool(body["paused"])
                if not paused:
                    for v in clients:
                        v.skip = True  # после паузы ждём ключевой кадр
            log("трансляция " + ("приостановлена" if paused else "продолжена"))

    def quit(self):
        threading.Timer(0.3, quit_app).start()  # сначала ответить окну


WINDOW_URL = os.path.join(admin.DIR, "window.url")  # адрес окна работающей копии: второй запуск открывает его


def tray(url):
    img = Image.open(os.path.join(BASE, "icon.png"))
    menu = pystray.Menu(
        pystray.MenuItem("Открыть CaspianScreen", lambda i, it: admin.open_window(url), default=True),  # и по щелчку на значке
        pystray.MenuItem("Выход", quit_app),
    )
    icon = pystray.Icon("CaspianScreen", img, "CaspianScreen", menu)
    admin.notify = lambda title, text: icon.notify(text, title)  # «доска пропала из сети» - уведомлением Windows
    icon.run()


if __name__ == "__main__":
    log(f"старт, Windows {sys.getwindowsversion().major}.{sys.getwindowsversion().minor}")
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        udp.bind(("", DISCOVERY_PORT))
    except OSError as e:
        log(f"порт поиска UDP {DISCOVERY_PORT} занят (копия уже запущена или другая программа): {e}")
        if "--service" in sys.argv:  # запуск службой (установщик, Veyon Master): копия уже есть, второй значок и окно не нужны
            sys.exit(0)
        try:  # программа уже работает в трее: показываем её окно
            with open(WINDOW_URL, encoding="utf-8") as f:
                admin.open_window(f.read().strip())
        except OSError:
            pass
        sys.exit(0)
    restore_pc_sound()  # прошлую копию могли убить, пока ПК был заглушён
    if audioroute:
        restore_route()
    first = next((int(a) for a in sys.argv[1:] if a.isdigit()), PORT)
    for port in range(first, first + 20):  # 8080 и т.п. часто заняты другими программами; доска узнаёт порт из поиска
        try:
            srv = Srv(("0.0.0.0", port), H)
            break
        except OSError as e:
            log(f"порт {port} занят: {e}")
    else:
        log("не нашёл свободный TCP-порт")
        sys.exit(1)
    srv.daemon_threads = True
    log(f"слушаю TCP {port}, UDP {DISCOVERY_PORT}")
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    threading.Thread(target=announce, args=(udp, port), daemon=True).start()
    threading.Thread(target=adapt, daemon=True).start()
    admin.stream = Stream(port)
    admin.lan_ip = lan_ip
    admin.host = HOST  # окно программы: привязки, сопряжение, права (API в host.py)
    HOST.files_cb = admin.files_in  # файлы от досок - в историю окна «Файлы»
    admin.cast_boot()  # сохранённые параметры трансляции (если включено «Запоминать параметры»)
    threading.Thread(target=housekeeping, daemon=True).start()
    url = admin.start()
    with open(WINDOW_URL, "w", encoding="utf-8") as f:
        f.write(url)
    if "--service" in sys.argv:  # служба: без значка в трее и без окна; окно открывает второй запуск программы (ярлык «Трансляция»)
        threading.Event().wait()
    if "--hidden" not in sys.argv:
        admin.open_window(url)
    try:
        tray(url)
    except Exception:
        log("трей упал:\n" + traceback.format_exc())
        raise
