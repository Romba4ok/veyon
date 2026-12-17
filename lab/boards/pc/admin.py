"""Окно CaspianScreen и управление досками. Находит доски с CaspianScreen в сети, показывает их экраны,
управляет касаниями и клавиатурой, перезагружает и выключает, ведёт журнал и расписание.

Интерфейс - страница pc/ui в окне Microsoft Edge в режиме приложения (--app): Edge есть в каждой
Windows 10/11, поэтому новых зависимостей нет. Python отдаёт страницу и API только на 127.0.0.1;
каждый запрос к API несёт случайный токен этого запуска в заголовке X-Token.

Запросы к доскам подписаны ключом админа (HMAC-SHA256) и несут растущий номер: сам ключ по сети не ходит,
а перехваченный запрос нельзя повторить. Ключ передаётся доске один раз: по ADB или сопряжением по коду."""
import ctypes, hashlib, hmac, ipaddress, json, os, re, secrets, shutil, socket, subprocess, sys, threading, time, \
    urllib.error, urllib.request, webbrowser
from concurrent.futures import ThreadPoolExecutor
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, quote, urlencode, urlsplit

import capsource
import cast
import edition
import fleet
from host import PERMS

VERSION = "1.1.0"
DEMO = edition.DEMO  # демонстрация: без управления досками (см. edition.py)
ANNOUNCE_PORT = 41235  # тот же номер в Agent.kt
PKG = "com.example.board_viewer"
DIR = os.path.join(os.environ.get("APPDATA", "."), "CaspianScreen")
KEY_FILE = os.path.join(DIR, "admin_key.txt")
OLD_KEY_FILE = os.path.join(DIR, "admin_key.old.txt")  # прежние ключи: доски, выключенные при смене ключа
BASE = getattr(sys, "_MEIPASS", os.path.dirname(os.path.abspath(__file__)))
UI = os.path.join(BASE, "ui")
EXE_DIR = os.path.dirname(sys.executable if getattr(sys, "frozen", False) else os.path.abspath(__file__))
APKS = {"arm64": "CaspianScreen-arm64.apk", "arm": "CaspianScreen.apk"}  # обновление досок: лежат рядом с exe
NO_WINDOW = 0x08000000  # adb без мигающей консоли
LOST_AFTER = 10  # с без объявлений - доска пропала из сети
TOKEN = secrets.token_urlsafe(18)


def admin_key():
    """Общий ключ этого админа: создаётся при первом запуске, доски получают его по ADB или по коду."""
    try:
        with open(KEY_FILE, encoding="utf-8") as f:
            if k := f.read().strip():
                return k
    except OSError:
        pass
    os.makedirs(DIR, exist_ok=True)
    k = secrets.token_hex(16)
    with open(KEY_FILE, "w", encoding="utf-8") as f:
        f.write(k)
    return k


def old_keys():
    try:
        with open(OLD_KEY_FILE, encoding="utf-8") as f:
            return [k for k in f.read().split() if k]
    except OSError:
        return []


KEY = "" if DEMO else admin_key()  # в демонстрации ключ админа не создаётся


def parse_announce(data):
    """b'CSBOARD2:8790:ca:13:<id>:Имя' (или старое b'CSBOARD:8790:ca:13:Имя')
    -> (порт, флаги, версия Android, имя, id) или None. Имя последним: в нём может быть двоеточие."""
    text = data.decode("utf-8", "replace")
    v2 = text.startswith("CSBOARD2:")
    parts = text.split(":", 5 if v2 else 4)
    if len(parts) != (6 if v2 else 5) or parts[0] not in ("CSBOARD", "CSBOARD2") or not parts[1].isdigit():
        return None
    return (int(parts[1]), parts[2], parts[3], parts[5], parts[4]) if v2 else \
        (int(parts[1]), parts[2], parts[3], parts[4], "")


def plate(name):
    """Имя доски -> (номер кабинета, остальное): 'Кабинет 605' -> ('605', 'Кабинет'); без номера - (None, имя).
    Номер - только отдельное число: в 'POCO M4 Pro' и 'Galaxy A52' цифры - часть модели, а не кабинет.
    Из нескольких - последнее: номер кабинета пишут в конце ('Maxon AR-65 605')."""
    m = ([None] + list(re.finditer(r"(?<![^\W_])\d+(?![^\W_])", name)))[-1]
    if not m:
        return None, name
    return m.group(), (name[:m.start()].rstrip(" -_№#") + " " + name[m.end():].lstrip(" -_")).strip()


def gesture(x0, y0, x1, y1, ms, w, h):
    """Нажатие мыши на картинке w x h -> параметры команды доски (координаты 0..1).
    Без сдвига - касание; держали дольше полсекунды - долгое нажатие."""
    if abs(x1 - x0) < 8 and abs(y1 - y0) < 8:
        tap = {"c": "tap", "x": round(x0 / w, 4), "y": round(y0 / h, 4)}
        return tap | ({"ms": min(int(ms), 3000)} if ms >= 500 else {})
    return {"c": "swipe", "x": round(x0 / w, 4), "y": round(y0 / h, 4),
            "x2": round(x1 / w, 4), "y2": round(y1 / h, 4), "ms": max(50, min(int(ms), 3000))}


# ---------- запросы к доскам ----------

_n_lock = threading.Lock()
_last_n = 0


def counter():
    """Строго растущий номер запроса (мкс): доска отвергает повторы и запросы старше 2 минут от последнего."""
    global _last_n
    with _n_lock:
        _last_n = max(_last_n + 1, time.time_ns() // 1000)
        return _last_n


def signed(path, params, key):
    """Параметры + n (номер) + s (HMAC-SHA256 от пути и отсортированных параметров). Так же проверяет Agent.kt."""
    p = {k: str(v) for k, v in params.items()} | {"n": str(counter())}
    msg = path + "\n" + "&".join(f"{k}={p[k]}" for k in sorted(p))
    return p | {"s": hmac.new(key.encode(), msg.encode("utf-8"), hashlib.sha256).hexdigest()}


def raw(ip, port, path, params, timeout=5):
    # quote, а не "+": Android Uri не превращает "+" в пробел
    url = f"http://{ip}:{port}{path}?" + urlencode(params, quote_via=quote)
    try:
        with urllib.request.urlopen(url, timeout=timeout) as r:
            return r.read()
    except urllib.error.HTTPError as e:
        raise RuntimeError(e.read().decode("utf-8", "replace") or f"HTTP {e.code}") from None


def call(ip, port, path, timeout=5, **params):
    try:
        return raw(ip, port, path, signed(path, params, KEY), timeout)
    except RuntimeError as e:
        if "bad key" not in str(e):
            raise
        # доска была выключена, когда меняли ключ: узнаём её по прежнему и сразу передаём новый
        for old in old_keys():
            try:
                out = raw(ip, port, path, signed(path, params, old), timeout)
            except RuntimeError as e2:
                if "bad key" in str(e2):
                    continue
                raise
            try:
                raw(ip, port, "/rekey", signed("/rekey", {"nk": KEY}, old), timeout)
                fleet.log("key", "Устройство получило новый ключ администратора", ip)
            except (RuntimeError, OSError):
                pass  # попробуем при следующем запросе
            return out
        raise


# ---------- ADB ----------

def adb_path():
    exe = os.path.join(EXE_DIR, "adb.exe")
    return exe if os.path.exists(exe) else shutil.which("adb")


def adb(*args, timeout=20):
    exe = adb_path()
    if not exe:
        raise RuntimeError("Не найден adb.exe. Скачайте Android platform-tools и положите adb.exe, "
                           "AdbWinApi.dll и AdbWinUsbApi.dll рядом с CaspianScreen.exe.")
    r = subprocess.run([exe, *args], capture_output=True, text=True, encoding="utf-8", errors="replace",
                       timeout=timeout, creationflags=NO_WINDOW)
    out = (r.stdout + r.stderr).strip()
    if r.returncode != 0:
        raise RuntimeError(out or f"adb {args[0]}: код {r.returncode}")
    return out


def adb_target(ip):
    """['-s', 'ip:5555'] для доски по сети или [] для единственной доски по USB."""
    if not ip:
        return []
    out = adb("connect", f"{ip}:5555")
    if "connected" not in out:  # adb connect возвращает 0 и при отказе
        raise RuntimeError(f"Не удалось подключиться к {ip}:5555. Проверьте, что на устройстве включена "
                           f"отладка по сети.\n{out}")
    return ["-s", f"{ip}:5555"]


def adb_poweroff(ip):
    adb(*adb_target(ip), "shell", "reboot", "-p")


def adb_setup(ip):
    """Один раз на доску: разрешения без вопросов на экране, служба управления, ключ админа."""
    s = [*adb_target(ip), "shell"]
    adb(*s, "appops", "set", PKG, "PROJECT_MEDIA", "allow")
    adb(*s, "appops", "set", PKG, "SYSTEM_ALERT_WINDOW", "allow")
    # необязательные; операций может не быть на этой версии Android или прошивке - тогда пропускаем:
    # TURN_SCREEN_ON - Android 14+, 10021/10020 - MIUI «окна из фона» и «экран блокировки» (Xiaomi, Redmi, POCO),
    # WRITE_SETTINGS - яркость, REQUEST_INSTALL_PACKAGES - обновление приложения с ПК
    for op in ("TURN_SCREEN_ON", "10021", "10020", "WRITE_SETTINGS", "REQUEST_INSTALL_PACKAGES"):
        try:
            adb(*s, "appops", "set", PKG, op, "allow")
        except RuntimeError:
            pass
    svc = f"{PKG}/{PKG}.ControlService"
    cur = adb(*s, "settings", "get", "secure", "enabled_accessibility_services")
    if svc not in cur:
        adb(*s, "settings", "put", "secure", "enabled_accessibility_services",
            f"{cur}:{svc}" if cur and cur != "null" else svc)
    adb(*s, "settings", "put", "secure", "accessibility_enabled", "1")
    # ключ - широковещательной командой в приёмник, закрытый разрешением DUMP: его может прислать только ADB и система,
    # а не другое приложение на доске. -f 32: доставить, даже если приложение ещё ни разу не запускали
    adb(*s, "am", "broadcast", "-f", "32", "-n", f"{PKG}/.SetupReceiver", "-a", f"{PKG}.SET_KEY", "--es", "key", KEY)
    adb(*s, "am", "start", "-n", f"{PKG}/.MainActivity")
    fleet.log("pair", "Устройство настроено по ADB", ip)


# ---------- доски ----------

class Board:
    def __init__(self, ip, port, flags, android, name, bid=""):
        self.ip, self.port, self.flags, self.android, self.name, self.id = ip, port, flags, android, name, bid
        self.seen = time.time()
        self.error = ""  # последняя ошибка снимка экрана

    def key(self):
        """Под этим ключом хранятся своё название и группа: постоянный id или, у старых версий приложения, имя."""
        return self.id or "name:" + self.name

    def title(self):
        alias = fleet.meta(self.key()).get("alias")
        if alias:
            return alias
        number, room = plate(self.name)
        return f"{room or 'Кабинет'} {number}" if number else self.name

    def status(self):
        """(вид, подробность): вид ok, warn или off."""
        if time.time() - self.seen > LOST_AFTER:
            return "off", "Нет сигнала больше 10 секунд"
        if self.error:
            return "warn", self.error
        if "c" not in self.flags:
            return "warn", "Нет картинки: на устройстве нажмите «Начать» в запросе записи экрана"
        if "a" not in self.flags:
            return "warn", "Управление выключено: на устройстве откройте «Удалённое управление»"
        return "ok", ""

    def view(self):
        kind, detail = self.status()
        m = fleet.meta(self.key())
        number, _ = plate(self.title())
        return {"ip": self.ip, "id": self.id, "name": self.name, "title": self.title(), "alias": m.get("alias", ""),
                "group": m.get("group", ""), "number": number, "android": self.android, "kind": kind,
                "detail": detail, "capture": "c" in self.flags, "seen": round(time.time() - self.seen)}


boards = {}  # ip -> Board
lock = threading.Lock()
listening = {"ok": None, "error": ""}  # слушает ли UDP-порт объявлений


def seen(ip, a):
    """Объявление доски a = (порт, флаги, android, имя, id) с адреса ip."""
    port, flags, android, name, bid = a
    with lock:
        if bid:  # доска сменила IP (другая сеть Wi-Fi, раздача): та же доска, старую запись убираем
            for old in [k for k, b in boards.items() if b.id == bid and k != ip]:
                del boards[old]
        b = boards.get(ip)
        if b:
            b.port, b.flags, b.android, b.name, b.id = port, flags, android, name, bid
            b.seen = time.time()
        else:
            boards[ip] = Board(ip, port, flags, android, name, bid)


def listen():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        s.bind(("", ANNOUNCE_PORT))
    except OSError as e:
        listening.update(ok=False, error=f"Порт UDP {ANNOUNCE_PORT} занят: {e}")
        return
    listening["ok"] = True
    while True:
        try:
            data, (ip, _) = s.recvfrom(512)
        except OSError:
            continue  # Windows кидает ConnectionReset
        if a := parse_announce(data):
            seen(ip, a)


def board(ip):
    with lock:
        b = boards.get(ip)
    if not b:
        raise LookupError("Устройство не найдено. Возможно, оно пропало из сети.")
    return b


def shot(ip, w):
    b = board(ip)
    try:
        jpg = call(b.ip, b.port, "/shot", timeout=3, w=max(64, min(int(w), 1920)))
        b.error = ""
        return jpg
    except RuntimeError as e:
        # нет ключа или ключ другого ПК: устройство ещё не настраивали с этого ПК
        b.error = "Не настроено: нажмите «Подключить устройство» → «По коду»" if "bad key" in str(e) else \
            "Нет картинки: на устройстве нажмите «Начать» в запросе записи экрана" if "no capture" in str(e) else str(e)
        raise RuntimeError(b.error) from None
    except OSError:
        b.error = "Устройство не отвечает"
        raise


# ---------- команды ----------

SIMPLE = {"back", "home", "recents", "wake", "sleep", "uncast", "reboot", "poweroff"}
KEYS = {"Backspace", "Delete", "Enter", "Tab", "Escape", "ArrowLeft", "ArrowRight", "Home", "End"}  # те же в ControlService.kt
NAMES = {"back": "Назад", "home": "Домой", "recents": "Приложения", "wake": "Разбудить экран", "sleep": "Погасить экран",
         "uncast": "Вернуть прежний ПК", "reboot": "Перезагрузить", "poweroff": "Выключить", "cast": "Показать экран этого ПК",
         "msg": "Показать сообщение", "msgclear": "Убрать сообщение", "vol": "Громкость", "bright": "Яркость",
         "open": "Открыть ссылку", "launch": "Запустить приложение", "update": "Обновить приложение"}


def ip_toward(ip):
    """Адрес этого ПК в сети, где доска: у ПК может быть несколько сетей (Wi-Fi, кабель, раздача)."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect((ip, 9))  # пакет не отправляется, только выбирается интерфейс
        return s.getsockname()[0]
    finally:
        s.close()


def devstate(b):
    """Громкость, яркость, экран, архитектура и версия приложения доски."""
    return json.loads(call(b.ip, b.port, "/state", timeout=4))


def apps(b):
    """Приложения доски, которые можно запустить: [{"label", "pkg"}]."""
    return json.loads(call(b.ip, b.port, "/apps", timeout=8))


def build(b, body):
    """Команда окна, группы или расписания -> параметры запроса /cmd к доске. Всё, что уходит на доску, проверяется здесь."""
    c = body.get("c")
    if "x0" in body:  # жест мышью на картинке экрана
        return gesture(*(float(body[k]) for k in ("x0", "y0", "x1", "y1", "ms", "w", "h")))
    if c in SIMPLE:
        return {"c": c}
    if c in ("text", "type"):  # text - заменить поле целиком, type - вставить у курсора (клавиатура ПК)
        return {"c": c, "t": str(body.get("t", ""))[:2000]}
    if c == "key" and body.get("k") in KEYS:
        return {"c": c, "kc": body["k"]}
    if c == "cast":  # показать на доске экран этого ПК; выбор ПК на самой доске не меняется
        st = need_stream().state()
        return {"c": c, "addr": f"{ip_toward(b.ip)}:{st['port']}", "name": st["name"]}
    if c == "msg":
        t = str(body.get("t", "")).strip()[:300]
        if not t:
            raise ValueError("Введите текст сообщения.")
        return {"c": c, "t": t, "min": max(0, min(int(body.get("min") or 0), 600))}  # 0 - пока не уберут
    if c == "msgclear":
        return {"c": "msg", "t": ""}
    if c in ("vol", "bright"):
        return {"c": c, "v": max(0, min(int(body.get("v", 50)), 100))}
    if c == "open":
        u = str(body.get("u", "")).strip()
        if u and not re.match(r"^[a-z][a-z0-9+.-]*:", u, re.I):
            u = "https://" + u
        if not re.match(r"^https?://\S+$", u) or len(u) > 2000:
            raise ValueError("Введите адрес сайта, например school.ru или https://school.ru/page.")
        return {"c": c, "u": u}
    if c == "launch":
        p = str(body.get("p", ""))
        if not re.fullmatch(r"[A-Za-z][\w.]{1,200}", p):
            raise ValueError("Выберите приложение из списка.")
        return {"c": c, "p": p}
    if c == "update":
        abi = devstate(b).get("abi", "")
        name = APKS["arm64" if "arm64" in abi else "arm"]
        if not os.path.exists(os.path.join(EXE_DIR, name)):
            raise ValueError(f"Положите {name} рядом с CaspianScreen.exe: доски скачивают обновление оттуда.")
        return {"c": c, "u": f"http://{ip_toward(b.ip)}:{need_stream().state()['port']}/update/{name}"}
    raise ValueError("Неизвестная команда")


def send(b, body):
    call(b.ip, b.port, "/cmd", timeout=8, **build(b, body))


def command(body):
    send(board(body.get("ip", "")), body)


def power(body):
    b, how = board(body.get("ip", "")), body.get("how")
    if how == "adb":
        adb_poweroff(b.ip)
    elif how in ("reboot", "poweroff"):
        send(b, {"c": how})
    else:
        raise ValueError("Неизвестное действие")
    fleet.log("cmd", f"«{b.title()}»: {NAMES[how if how != 'adb' else 'poweroff'].lower()}", b.ip)


def group_run(ips, body, who="Группа"):
    """Одна команда на многих досках сразу, параллельно. Возвращает итог по каждой."""
    with lock:
        targets = [boards[ip] for ip in ips if ip in boards]

    def one(b):
        try:
            send(b, body)
            return {"ip": b.ip, "title": b.title(), "ok": True}
        except Exception as e:
            msg = "не отвечает" if isinstance(e, OSError) and not isinstance(e, RuntimeError) else str(e)
            return {"ip": b.ip, "title": b.title(), "ok": False, "error": msg}

    with ThreadPoolExecutor(16) as ex:
        results = list(ex.map(one, targets))
    ok = sum(r["ok"] for r in results)
    fail = [r["title"] for r in results if not r["ok"]]
    fleet.log("schedule" if who == "Расписание" else "cmd",
              f"{who}: {NAMES.get(body.get('c'), body.get('c')).lower()} — выполнено на {ok} из {len(results)}"
              + (f"; не удалось: {', '.join(fail[:5])}" + ("…" if len(fail) > 5 else "") if fail else ""))
    return {"results": results, "ok": ok, "total": len(results)}


def group(body):
    ips = [str(ip) for ip in body.get("ips", [])][:500]
    if not ips:
        raise ValueError("Выберите устройства.")
    return group_run(ips, body)


def ips_for(target):
    """'all' или 'group:Имя' -> адреса досок на связи."""
    with lock:
        bs = [b for b in boards.values() if b.status()[0] != "off"]
    if target.startswith("group:"):
        g = target[6:]
        bs = [b for b in bs if fleet.meta(b.key()).get("group") == g]
    return [b.ip for b in bs]


PAIR_ERRORS = {
    "bad code": "Неверный код. Сверьте цифры с экраном устройства.",
    "pairing off": "На устройстве нет действующего кода: откройте там «Удалённое управление» → «Показать код».",
    "bad key format": "Ключ администратора повреждён: удалите admin_key.txt и перезапустите программу.",
    "bad key": "На устройстве старая версия CaspianScreen без подключения по коду: обновите приложение или подключите по ADB.",
}


def pair(body):
    """Подключение без ADB: код с экрана доски подтверждает, что админ рядом с ней, и доска принимает ключ по Wi-Fi.
    shortcut: ключ в этом единственном запросе идёт открытым текстом (его защищает только код и 10 минут);
    в недоверенной сети подключайте по ADB."""
    b = board(body.get("ip", ""))
    code = re.sub(r"\s", "", str(body.get("code", "")))
    if not re.fullmatch(r"\d{6}", code):
        raise ValueError("Введите 6 цифр кода с экрана устройства.")
    try:
        raw(b.ip, b.port, "/pair", {"code": code, "k": KEY})
    except RuntimeError as e:
        raise ValueError(PAIR_ERRORS.get(str(e), str(e))) from None
    b.error = ""
    fleet.log("pair", f"«{b.title()}» подключено по коду", b.ip)


def setup(body):
    ip = str(body.get("ip", "")).strip()
    if ip:
        try:
            ipaddress.IPv4Address(ip)  # в adb попадает только настоящий адрес
        except ValueError:
            raise ValueError("Введите IP-адрес в виде 192.168.1.50.") from None
    adb_setup(ip)


def set_meta(body):
    b = board(body.get("ip", ""))
    fleet.set_meta(b.key(), body.get("alias", ""), body.get("group", ""))


def rotate_key(_body=None):
    """Новый ключ админа. Доски на связи получают его сразу, выключенные - при первом обращении после включения."""
    global KEY
    olds = [KEY] + [k for k in old_keys() if k != KEY]
    new = secrets.token_hex(16)
    with open(OLD_KEY_FILE, "w", encoding="utf-8") as f:
        f.write("\n".join(olds[:5]))  # старше пяти смен - устройство придётся подключить заново
    with open(KEY_FILE, "w", encoding="utf-8") as f:
        f.write(new)
    KEY = new
    fleet.log("key", "Ключ администратора заменён")
    with lock:
        online = [b for b in boards.values() if b.status()[0] != "off"]
    done = 0
    for b in online:  # любой запрос к доске со старым ключом сразу передаёт ей новый (см. call)
        try:
            devstate(b)
            done += 1
        except Exception:
            pass
    return {"updated": done, "pending": len(online) - done}


def nettest(body):
    """Проверка связи ПК - доска: задержка и потери на 10 коротких запросах, скорость на 1 МБ."""
    b = board(body.get("ip", ""))
    rtts, lost = [], 0
    for _ in range(10):
        t0 = time.perf_counter()
        try:
            call(b.ip, b.port, "/ping", timeout=2, kb=0)
            rtts.append((time.perf_counter() - t0) * 1000)
        except Exception:
            lost += 1
    mbps = None
    try:
        t0 = time.perf_counter()
        data = call(b.ip, b.port, "/ping", timeout=20, kb=1024)
        mbps = round(len(data) * 8 / (time.perf_counter() - t0) / 1e6, 1)
    except Exception:
        pass
    avg = round(sum(rtts) / len(rtts)) if rtts else None
    verdict = ("Связи нет" if not rtts else
               "Плохо: картинка будет рваться" if lost >= 3 or (mbps is not None and mbps < 2) or avg > 150 else
               "Терпимо: возможны рывки" if lost or (mbps is not None and mbps < 8) or avg > 60 else "Хорошо")
    fleet.log("cmd", f"Проверка связи с «{b.title()}»: {verdict.lower()}", b.ip)
    return {"rtt_avg": avg, "rtt_min": round(min(rtts)) if rtts else None, "rtt_max": round(max(rtts)) if rtts else None,
            "lost": lost, "sent": 10, "mbps": mbps, "verdict": verdict}


# Трансляция этого ПК (server.py): она подключает сюда свои функции. Без неё (python admin.py) - только доски.
stream = None  # объект с state() -> dict, set(body), sources() и quit()
notify = None  # notify(заголовок, текст): уведомление Windows из значка в трее
host = None  # host.Host: привязанные устройства, сопряжение, права (server.py); без него раздел «Привязанные устройства» недоступен


def need_stream():
    if not stream:
        raise LookupError("Трансляция не запущена")
    return stream


def forget_moved():
    """Старые версии приложения без id: доска сменила IP, по старому адресу пропала, по новому объявилась.
    Пропавшую запись убираем, если одноимённая доска на связи, иначе карточка висела бы рядом с ней офлайн.
    shortcut: две такие доски с одинаковым именем, одну выключили - выключенная пропадёт из списка, а не станет «офлайн»."""
    with lock:
        online = {b.name for b in boards.values() if not b.id and b.status()[0] != "off"}
        for ip in [ip for ip, b in boards.items() if not b.id and b.status()[0] == "off" and b.name in online]:
            del boards[ip]


def need_host():
    if not host:
        raise LookupError("Доступно в основной программе")
    return host


lan_ip = lambda: ""  # server.py подставляет свою (адрес выбранного интерфейса)


def host_state():
    """Привязанные устройства (без ключей), сопряжение и активное управление - для раздела окна."""
    if not host:
        return {"available": False}
    return {"available": True, "perms": list(PERMS), "devices": host.devices(), "control": host.control_state(),
            "pairing": host.pairing_state(), "now": host.now(),
            # как этот ПК виден доске: имя в сети, адрес и порт (окно «Добавить» в Master показывает их рядом с кодом)
            "name": host.name() if callable(getattr(host, "name", None)) else "", "ip": lan_ip(),
            "port": getattr(stream, "port", 0)}


def host_dev(body):
    """dev_id из тела окна -> он же; неизвестный id - 404 с понятным текстом (KeyError от Host не показываем)."""
    d = str(body.get("dev_id", ""))
    if d not in {x["dev_id"] for x in need_host().devices()}:
        raise LookupError("Устройство не найдено: возможно, привязка уже отозвана.")
    return d


def host_open(body):
    th = body.get("temp_hours")
    if th is not None:
        th = int(th)
        if not 1 <= th <= 168:
            raise ValueError("Срок временного доступа: от 1 до 168 часов.")
    return need_host().open_pairing(th)


def host_perms(body):
    d, perms = host_dev(body), body.get("perms")
    if not isinstance(perms, list) or not all(isinstance(p, str) for p in perms) or not set(perms) <= set(PERMS):
        raise ValueError("Неизвестное право.")
    host.set_perms(d, perms)


def host_pair_decide(body, approve):
    pid = str(body.get("pair_id", ""))
    if not (host.approve if approve else host.deny)(pid):  # host есть: host_dev/need_host вызваны раньше
        raise LookupError("Запрос уже закрыт: время вышло или доска передумала.")


def host_rename(body):
    d = host_dev(body)
    name = str(body.get("name", "")).strip()
    if not name:
        raise ValueError("Введите название устройства.")
    host.rename(d, name, str(body.get("room", "")).strip())


# ---------- «Транслировать» и «Файлы» (cast.py) ----------

_cast, _share = None, None


def _boards():
    with lock:
        return list(boards.values())


def need_cast():
    """Caster создаётся при первом обращении: к этому времени server.py уже подключил трансляцию и Host."""
    global _cast
    if not _cast:
        need_host()
        _cast = cast.Caster(host, _boards, need_stream(), DIR)
    return _cast


def need_share():
    global _share
    if not _share:
        need_host()
        _share = cast.Share(host, _boards, need_stream(), DIR)
    return _share


def cast_tick():
    """Раз в секунду из server.housekeeping: сеансы показа, временное право управления."""
    if _cast:
        _cast.tick()


def cast_boot():
    try:
        need_cast().boot()
    except Exception:
        pass


def files_in(dev, name, size):
    """Host принял файл от доски: запись в историю окна «Файлы»."""
    need_share().record_in(dev, name, size)


def cast_state():
    if not (host and stream):
        return {"available": False}
    return need_cast().state()


def share_state():
    if not (host and stream):
        return {"available": False}
    return need_share().state() | {"available": True}


def cast_thumb(q):
    ms = capsource.monitors()
    i = int(q.get("m", 0))
    if not 0 <= i < len(ms):
        raise LookupError("Такого монитора нет.")
    return cast.monitor_thumb(ms[i])


def state():
    forget_moved()
    with lock:
        items = [b.view() for b in boards.values()]
    items.sort(key=lambda v: (v["group"] == "", v["group"].lower(), v["number"] is None, int(v["number"] or 0), v["title"]))
    return {"boards": items, "listening": listening, "adb": bool(adb_path()), "version": VERSION,
            "groups": fleet.groups(), "alerts": fleet.journal(limit=20),
            "stream": stream.state() if stream else None,
            "control": host.control_state() if host else None, "demo": DEMO}


def settings():
    if DEMO:
        return {"demo": True, "version": VERSION}
    return {"key": KEY, "key_file": KEY_FILE, "old_keys": len(old_keys()), "adb": adb_path() or "",
            "listening": listening, "port": ANNOUNCE_PORT, "version": VERSION}


# ---------- фоновые задачи ----------

def watch():
    """Журнал и уведомления: доска появилась, пропала, вернулась, у неё проблема."""
    prev, asked = {}, None
    while True:
        time.sleep(2)
        try:  # запрос привязки: уведомление, даже если окно свёрнуто
            p = host.pairing_state()["pending"] if host else None
            if p and p["pair_id"] != asked and notify:
                notify("CaspianScreen", f"«{p['name']}» просит привязку: откройте окно программы")
            asked = p["pair_id"] if p else None
        except Exception:
            pass
        with lock:
            now = [(b.key(), b.title(), b.ip, *b.status()) for b in boards.values()]
        for key, title, ip, kind, detail in now:
            p = prev.get(key)
            if p is None:
                fleet.log("add", f"«{title}» в сети", ip)
            elif p != kind:
                if kind == "off":
                    fleet.log("off", f"«{title}» пропало из сети", ip)
                    if notify:
                        try:
                            notify("CaspianScreen", f"«{title}» пропало из сети")
                        except Exception:
                            pass
                elif p == "off":
                    fleet.log("on", f"«{title}» снова в сети", ip)
                elif kind == "warn":
                    fleet.log("warn", f"«{title}»: {detail}", ip)
                else:
                    fleet.log("ok", f"«{title}»: проблема решена", ip)
            prev[key] = kind


def scheduler():
    while True:
        time.sleep(10)
        for t in fleet.due():
            body = {"c": "msgclear"} if t["action"] == "msgclear" else \
                {"c": t["action"], "t": t["text"]} if t["action"] == "msg" else {"c": t["action"]}
            threading.Thread(target=group_run, args=(ips_for(t["target"]), body, "Расписание"), daemon=True).start()


# ---------- локальный сервер интерфейса ----------

TYPES = {".html": "text/html; charset=utf-8", ".css": "text/css; charset=utf-8",
         ".js": "text/javascript; charset=utf-8", ".svg": "image/svg+xml", ".ttf": "font/ttf",
         ".ico": "image/x-icon", ".png": "image/png", ".txt": "text/plain; charset=utf-8"}
POSTS = {
         "/api/host/pair/open": host_open, "/api/host/pair/close": lambda b: need_host().close_pairing(),
         "/api/host/pair/approve": lambda b: (need_host(), host_pair_decide(b, True)),
         "/api/host/pair/deny": lambda b: (need_host(), host_pair_decide(b, False)),
         "/api/host/rename": host_rename, "/api/host/perms": host_perms,
         "/api/host/block": lambda b: need_host().block(host_dev(b), bool(b.get("on", True))),
         "/api/host/remove": lambda b: need_host().remove(host_dev(b)), "/api/host/kick": lambda b: need_host().kick(host_dev(b)),
         "/api/host/control/stop": lambda b: need_host().stop_control(),
         "/api/cast/start": lambda b: {"results": need_cast().start(b.get("dev_ids") or [], bool(b.get("control")))},
         "/api/cast/stop": lambda b: {"results": need_cast().stop(str(b["dev_id"]) if b.get("dev_id") else None)},
         "/api/cast/options": lambda b: need_cast().set_prefs(b),
         "/api/share/pick": lambda b: {"files": need_share().pick()},
         "/api/share/unpick": lambda b: need_share().unpick(str(b.get("token", ""))),
         "/api/share/send": lambda b: need_share().send(b.get("tokens") or [], b.get("dev_ids") or []),
         "/api/share/cancel": lambda b: need_share().cancel(int(b["id"]) if b.get("id") else None),
         "/api/share/open": lambda b: need_share().open_received(),
         "/api/cmd": command, "/api/power": power, "/api/setup": setup, "/api/pair": pair, "/api/group": group,
         "/api/meta": set_meta, "/api/rotate-key": rotate_key, "/api/nettest": nettest,
         "/api/schedule": fleet.save_task, "/api/schedule/delete": lambda b: fleet.delete_task(str(b.get("id", ""))),
         "/api/stream": lambda b: need_stream().set(b), "/api/quit": lambda b: need_stream().quit()}
GETS = {
    "/api/host": lambda q: host_state(),
    "/api/cast": lambda q: cast_state(),
    "/api/share": lambda q: share_state(),
    "/api/state": lambda q: state(),
    "/api/settings": lambda q: settings(),
    "/api/journal": lambda q: fleet.journal(float(q.get("since") or 0), 500),
    "/api/schedule": lambda q: {"tasks": [t | {"text_ru": fleet.describe(t)} for t in fleet.tasks()],
                                "actions": fleet.ACTIONS, "groups": fleet.groups()},
    "/api/devstate": lambda q: devstate(board(q.get("ip", ""))),
    "/api/apps": lambda q: apps(board(q.get("ip", ""))),
    "/api/sources": lambda q: need_stream().sources(),
}

if DEMO:  # запросы управления досками в демонстрации не существуют
    for _p in ("/api/cmd", "/api/power", "/api/setup", "/api/pair", "/api/group", "/api/meta", "/api/rotate-key",
               "/api/nettest", "/api/schedule", "/api/schedule/delete"):
        POSTS.pop(_p, None)
    for _p in ("/api/journal", "/api/schedule", "/api/devstate", "/api/apps"):
        GETS.pop(_p, None)


class Api(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"  # keep-alive: окно грузит ~35 файлов, не открываем на каждый соединение

    def log_message(self, *a):
        pass

    def reply(self, code, body, ctype="application/json; charset=utf-8"):
        if isinstance(body, (dict, list)):
            body = json.dumps(body, ensure_ascii=False).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def authed(self):
        # чужая страница в браузере не может прислать этот заголовок без CORS, а CORS мы не разрешаем
        return secrets.compare_digest(self.headers.get("X-Token", ""), TOKEN)

    def fail(self, e):
        code = 404 if isinstance(e, LookupError) else 400 if isinstance(e, ValueError) else 502
        msg = str(e) or e.__class__.__name__
        if isinstance(e, OSError) and not isinstance(e, RuntimeError):
            msg = "Устройство не отвечает. Проверьте, что оно включено и в той же сети."
        self.reply(code, {"error": msg})

    def do_GET(self):
        u = urlsplit(self.path)
        if u.path.startswith("/api/"):
            if not self.authed():
                return self.reply(403, {"error": "Нет доступа"})
            q = {k: v[0] for k, v in parse_qs(u.query).items()}
            try:
                if u.path == "/api/cast/thumb":
                    return self.reply(200, cast_thumb(q), "image/jpeg")
                if u.path == "/api/shot" and not DEMO:
                    return self.reply(200, shot(q.get("ip", ""), q.get("w", 320)), "image/jpeg")
                if fn := GETS.get(u.path):
                    return self.reply(200, fn(q))
            except Exception as e:
                return self.fail(e)
            return self.reply(404, {"error": "Нет такого запроса"})
        if u.path == "/favicon.ico":
            full = os.path.join(BASE, "icon.ico")
        else:
            full = os.path.normpath(os.path.join(UI, "index.html" if u.path == "/" else u.path.lstrip("/")))
            if not full.startswith(UI + os.sep):  # ../ за пределы папки интерфейса
                return self.reply(404, b"", "text/plain")
        try:
            with open(full, "rb") as f:
                data = f.read()
        except OSError:
            return self.reply(404, b"", "text/plain")
        self.reply(200, data, TYPES.get(os.path.splitext(full)[1], "application/octet-stream"))

    def do_POST(self):
        fn = POSTS.get(urlsplit(self.path).path)
        if not fn:
            return self.reply(404, {"error": "Нет такого запроса"})
        if not self.authed():
            return self.reply(403, {"error": "Нет доступа"})
        try:
            body = json.loads(self.rfile.read(int(self.headers.get("Content-Length") or 0)) or b"{}")
            res = fn(body)
            self.reply(200, res if isinstance(res, (dict, list)) else {"ok": True})
        except Exception as e:
            self.fail(e)


def browser():
    for p in (r"%ProgramFiles(x86)%\Microsoft\Edge\Application\msedge.exe",
              r"%ProgramFiles%\Microsoft\Edge\Application\msedge.exe",
              r"%ProgramFiles%\Google\Chrome\Application\chrome.exe",
              r"%LocalAppData%\Google\Chrome\Application\chrome.exe"):
        if os.path.exists(p := os.path.expandvars(p)):
            return p
    return None


def open_window(url):
    """Окно приложения без вкладок и адресной строки. Свой профиль - свой процесс: его конец = закрытие окна."""
    exe = browser()
    if not exe:
        webbrowser.open(url)
        return None
    return subprocess.Popen([exe, f"--app={url}", f"--user-data-dir={os.path.join(DIR, 'window')}",
                             "--window-size=1440,900", "--no-first-run", "--no-default-browser-check",
                             "--disable-features=Translate", "--lang=ru"])


def start(port=0):
    """Поиск досок, журнал, расписание и сервер окна в фоне. Возвращает адрес окна."""
    # демонстрация: доски не ищем и не опрашиваем, расписание не ведём; остаётся watch (запрос привязки - уведомлением)
    for fn in ((watch,) if DEMO else (listen, watch, scheduler)):
        threading.Thread(target=fn, daemon=True).start()
    ThreadingHTTPServer.request_queue_size = 64  # по умолчанию 5: при открытии окна часть файлов не загружалась
    srv = ThreadingHTTPServer(("127.0.0.1", port), Api)
    srv.daemon_threads = True
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return f"http://127.0.0.1:{srv.server_port}/?t={TOKEN}"


def main():
    """Только доски, без трансляции: python admin.py, или --serve <порт> для проверки вёрстки в браузере."""
    if "--serve" in sys.argv:
        print(start(int(sys.argv[sys.argv.index("--serve") + 1])), flush=True)
        threading.Event().wait()
    ctypes.windll.kernel32.CreateMutexW(None, False, "CaspianAdmin.single")
    if ctypes.windll.kernel32.GetLastError() == 183:  # ERROR_ALREADY_EXISTS
        sys.exit(0)
    url = start()
    p = open_window(url)
    if p:
        p.wait()
    else:
        threading.Event().wait()  # окно в обычном браузере: когда его закроют, не узнать


if __name__ == "__main__":
    main()
