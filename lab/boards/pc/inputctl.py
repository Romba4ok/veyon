"""Управление ПК с доски (docs/PROTOCOL.md §7): события 0..1 -> SendInput. Только ctypes.
Логика (маппинг, фильтры, сборка INPUT) отделена от отправки: sender внедряется, в тестах - заглушка."""
import ctypes, math, threading, time
from ctypes import wintypes

try:  # как в capsource: реальные пиксели; повторный вызов безопасен (вернёт E_ACCESSDENIED, не исключение)
    ctypes.windll.shcore.SetProcessDpiAwareness(2)
except Exception:
    pass

MAX_TEXT, MAX_SCROLL, MAX_EVENTS = 200, 1200, 500

# --- низкоуровневые записи ---
MOVE, LDOWN, LUP, RDOWN, RUP, MDOWN, MUP, WHEEL, HWHEEL, VDESK, ABS = 1, 2, 4, 8, 16, 32, 64, 0x800, 0x1000, 0x4000, 0x8000
KEXT, KUP, KUNI = 1, 2, 4
BTN = {"l": (LDOWN, LUP), "r": (RDOWN, RUP), "m": (MDOWN, MUP)}


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", wintypes.LONG), ("dy", wintypes.LONG), ("mouseData", wintypes.DWORD),
                ("dwFlags", wintypes.DWORD), ("time", wintypes.DWORD), ("dwExtraInfo", ctypes.c_size_t)]


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", wintypes.WORD), ("wScan", wintypes.WORD), ("dwFlags", wintypes.DWORD),
                ("time", wintypes.DWORD), ("dwExtraInfo", ctypes.c_size_t)]


class _U(ctypes.Union):  # HARDWAREINPUT не нужен, но размер union должен совпасть с системным (берётся по MOUSEINPUT)
    _fields_ = [("mi", MOUSEINPUT), ("ki", KEYBDINPUT)]


class INPUT(ctypes.Structure):
    _anonymous_ = ("u",)
    _fields_ = [("type", wintypes.DWORD), ("u", _U)]  # type: 0 мышь, 1 клавиатура


def _mouse(flags, x=0, y=0, data=0):
    r = INPUT(type=0)
    r.mi = MOUSEINPUT(x, y, data & 0xFFFFFFFF, flags, 0, 0)
    return r


def _key(vk, flags=0, scan=0):
    r = INPUT(type=1)
    r.ki = KEYBDINPUT(vk, scan, flags, 0, 0)
    return r


def system_sender(recs):
    """Настоящий SendInput. Возвращает, сколько записей принято (0 - отказ: UAC/защищённый стол)."""
    n = len(recs)
    if not n:
        return 0
    arr = (INPUT * n)(*recs)
    try:
        return int(ctypes.windll.user32.SendInput(n, arr, ctypes.sizeof(INPUT)))
    except Exception:
        return 0


def system_vscreen():
    """(x, y, w, h) виртуального экрана."""
    g = ctypes.windll.user32.GetSystemMetrics
    return g(76), g(77), g(78), g(79)  # SM_X/Y/CX/CYVIRTUALSCREEN


# --- белый список клавиш ---
VK = {"ENTER": 0x0D, "ESC": 0x1B, "TAB": 0x09, "BACK": 0x08, "DELETE": 0x2E, "SPACE": 0x20,
      "LEFT": 0x25, "UP": 0x26, "RIGHT": 0x27, "DOWN": 0x28, "HOME": 0x24, "END": 0x23, "PGUP": 0x21, "PGDN": 0x22,
      "CTRL": 0x11, "ALT": 0x12, "SHIFT": 0x10, "WIN": 0x5B}
VK.update({chr(c): c for c in range(0x41, 0x5B)})
VK.update({chr(c): c for c in range(0x30, 0x3A)})
VK.update({"F%d" % i: 0x6F + i for i in range(1, 13)})
EXTENDED = {"LEFT", "UP", "RIGHT", "DOWN", "HOME", "END", "PGUP", "PGDN", "DELETE", "WIN"}


def forbidden(keys):
    """Комбинации, опасные для сеанса: Ctrl+Alt+Del, Win+L."""
    k = set(keys)
    return {"CTRL", "ALT", "DELETE"} <= k or {"WIN", "L"} <= k


def _num(v):
    return isinstance(v, (int, float)) and not isinstance(v, bool) and math.isfinite(v)


class Controller:
    def __init__(self, on_idle=None, sender=None, vscreen=None):
        self.on_idle = on_idle  # вызывается из check_idle() при простое
        self._send = sender or system_sender
        self._vscreen = vscreen or system_vscreen
        self._lock = threading.RLock()
        self._rect = None
        self._btns = []  # зажатые кнопки мыши (в порядке нажатия)
        self._keys = []  # зажатые клавиши
        self.last_activity = time.monotonic()
        self.dropped = 0  # сколько мусорных/отброшенных событий за сеанс (для журнала)

    # --- сеанс ---
    def open(self, rect):
        with self._lock:
            self.release_all()
            self._rect = {k: float(rect[k]) for k in ("x", "y", "w", "h")}
            if self._rect["w"] <= 0 or self._rect["h"] <= 0:
                self._rect = None
                raise ValueError("bad rect")
            self.dropped = 0
            self.last_activity = time.monotonic()

    def release_all(self):
        with self._lock:
            recs = [_mouse(BTN[b][1]) for b in reversed(self._btns)]
            recs += [self._krec(k, False) for k in reversed(self._keys)]
            self._btns, self._keys = [], []
            if recs:
                self._send(recs)  # при отказе ничего больше не сделать

    def close(self):
        with self._lock:
            self.release_all()
            self._rect = None

    def check_idle(self, timeout=5.0):
        """Нет событий дольше timeout: отпустить всё и позвать on_idle. True, если сработало."""
        with self._lock:
            if self._rect is None or time.monotonic() - self.last_activity <= timeout:
                return False
            self.release_all()
        if self.on_idle:
            self.on_idle()
        return True

    # --- чистая логика ---
    def _pos(self, ev):
        """Координаты события -> (abs_x, abs_y) в 0..65535 или None, если вне области/мусор."""
        x, y = ev.get("x"), ev.get("y")
        if not (_num(x) and _num(y)) or not (0 <= x <= 1 and 0 <= y <= 1) or self._rect is None:
            return None
        r = self._rect
        px, py = r["x"] + x * r["w"], r["y"] + y * r["h"]
        vx, vy, vw, vh = self._vscreen()
        if vw < 1 or vh < 1:
            return None
        n = lambda p, o, s: max(0, min(65535, round((p - o) * 65535 / max(s - 1, 1))))  # итог в диапазоне SendInput
        return n(px, vx, vw), n(py, vy, vh)

    @staticmethod
    def _krec(name, down):
        return _key(VK[name], (0 if down else KUP) | (KEXT if name in EXTENDED else 0))

    def _move(self, p):
        return _mouse(MOVE | ABS | VDESK, p[0], p[1])

    def build(self, ev):
        """Событие -> (список INPUT, действие над состоянием) или None, если отброшено. Состояние не меняет."""
        if not isinstance(ev, dict):
            return None
        t = ev.get("t")
        if t == "hb":
            return [], None
        if t == "move":
            p = self._pos(ev)
            return ([self._move(p)], None) if p else None
        if t in ("down", "up", "click"):
            b = ev.get("b")
            if b not in BTN or (t == "down" and b not in ("l", "r", "m")) or (t == "click" and b == "m"):
                return None
            p = self._pos(ev)
            d, u = BTN[b]
            if t == "down":
                return ([self._move(p), _mouse(d)], ("bd", b)) if p and b not in self._btns else None
            if t == "up":
                if b not in self._btns:
                    return None  # отпускать нечего
                # up вне области всё равно отпускает кнопку (иначе залипнет), только без перемещения
                return (([self._move(p)] if p else []) + [_mouse(u)], ("bu", b))
            n = ev.get("n", 1)
            if not p or n not in (1, 2) or isinstance(n, bool):
                return None
            return ([self._move(p)] + [_mouse(f) for _ in range(n) for f in (d, u)], None)
        if t == "scroll":
            dy, dx = ev.get("dy", 0), ev.get("dx", 0)
            if not (_num(dy) and _num(dx)):
                return None
            cl = lambda v: max(-MAX_SCROLL, min(MAX_SCROLL, int(v)))
            dy, dx = cl(dy), cl(dx)
            recs = ([_mouse(WHEEL, data=dy)] if dy else []) + ([_mouse(HWHEEL, data=dx)] if dx else [])
            return (recs, None) if recs else None
        if t == "key":
            k, down = self._vk(ev.get("vk")), ev.get("down")
            if k is None or k == "WIN" or not isinstance(down, bool):
                return None
            if down:
                if forbidden(self._keys + [k]):
                    return None
                return [self._krec(k, True)], ("kd", k)
            return ([self._krec(k, False)], ("ku", k)) if k in self._keys else None
        if t == "combo":
            keys = ev.get("keys")
            if not isinstance(keys, list) or not 1 <= len(keys) <= 4:
                return None
            ks = [self._vk(k) for k in keys]
            if None in ks or len(set(ks)) != len(ks) or forbidden(ks + self._keys):
                return None
            return [self._krec(k, True) for k in ks] + [self._krec(k, False) for k in reversed(ks)], None
        if t == "text":
            s = ev.get("s")
            if not isinstance(s, str) or len(s) > MAX_TEXT:
                return None
            recs = []
            for ch in s:
                if ch == "\n" or ch == "\t":
                    n = "ENTER" if ch == "\n" else "TAB"
                    recs += [self._krec(n, True), self._krec(n, False)]
                elif ord(ch) >= 0x20 and ord(ch) != 0x7F:
                    b = ch.encode("utf-16-le")  # суррогаты уходят двумя единицами
                    for i in range(0, len(b), 2):
                        w = int.from_bytes(b[i:i + 2], "little")
                        recs += [_key(0, KUNI, w), _key(0, KUNI | KUP, w)]
            return (recs, None) if recs else None
        return None

    @staticmethod
    def _vk(name):
        return name.upper() if isinstance(name, str) and name.upper() in VK else None

    # --- применение ---
    def apply(self, events):
        """Применяет события §7, возвращает число применённых. Мусор игнорирует."""
        n = 0
        if not isinstance(events, list):
            return 0
        with self._lock:
            if self._rect is None:
                return 0
            for ev in events[:MAX_EVENTS]:
                try:
                    if isinstance(ev, dict) and ev.get("t") in ("hb", "move", "down", "up", "click", "scroll", "key", "combo", "text"):
                        self.last_activity = time.monotonic()
                    r = self.build(ev)
                    if r is None:
                        self.dropped += 1
                        continue
                    recs, st = r
                    if recs and self._send(recs) < len(recs):
                        self.dropped += 1  # SendInput отказал (UAC и т.п.) - не применено
                        continue
                    if st:
                        a, v = st
                        lst = self._btns if a[0] == "b" else self._keys
                        lst.append(v) if a[1] == "d" else lst.remove(v)
                    n += 1
                except Exception:
                    self.dropped += 1
        return n
