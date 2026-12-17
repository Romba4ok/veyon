"""Что транслировать: весь монитор, область монитора или одно окно. Настройка - %APPDATA%\\CaspianScreen\\source.json."""
import ctypes, json, os
from ctypes import wintypes

FILE = os.path.join(os.environ.get("APPDATA", "."), "CaspianScreen", "source.json")
DEFAULT = {"mode": "monitor", "monitor": 0, "x": 0, "y": 0, "w": 1280, "h": 720, "window": "", "cursor": True}

try:  # реальные пиксели, а не масштабированные Windows: иначе размеры мониторов и областей не совпадут с ffmpeg
    ctypes.windll.shcore.SetProcessDpiAwareness(2)
except Exception:
    pass


class MONITORINFO(ctypes.Structure):
    _fields_ = [("cbSize", wintypes.DWORD), ("rcMonitor", wintypes.RECT), ("rcWork", wintypes.RECT),
                ("dwFlags", wintypes.DWORD)]


def monitors():
    """[{x, y, w, h, primary}]: основной первым.
    shortcut: номер монитора для ddagrab (output_idx) - порядок выходов видеокарты; обычно основной - 0, но на ПК
    с несколькими видеокартами порядок может не совпасть с этим списком - тогда выбрать соседний номер."""
    out = []
    proc = ctypes.WINFUNCTYPE(ctypes.c_int, wintypes.HMONITOR, wintypes.HDC, ctypes.POINTER(wintypes.RECT), wintypes.LPARAM)

    def cb(h, _hdc, _r, _d):
        mi = MONITORINFO()
        mi.cbSize = ctypes.sizeof(MONITORINFO)
        ctypes.windll.user32.GetMonitorInfoW(h, ctypes.byref(mi))
        r = mi.rcMonitor
        out.append({"x": r.left, "y": r.top, "w": r.right - r.left, "h": r.bottom - r.top, "primary": bool(mi.dwFlags & 1)})
        return 1

    try:
        ctypes.windll.user32.EnumDisplayMonitors(None, None, proc(cb), 0)
    except Exception:
        pass
    out.sort(key=lambda m: not m["primary"])
    return out or [{"x": 0, "y": 0, "w": 1920, "h": 1080, "primary": True}]


def windows():
    """Заголовки видимых окон верхнего уровня, которые можно транслировать (не свёрнутые, с заголовком)."""
    titles = []
    u = ctypes.windll.user32
    proc = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)

    def cb(h, _):
        if u.IsWindowVisible(h) and not u.IsIconic(h) and (n := u.GetWindowTextLengthW(h)) > 0:
            buf = ctypes.create_unicode_buffer(n + 1)
            u.GetWindowTextW(h, buf, n + 1)
            t = buf.value.strip()
            if t and t not in ("Program Manager",) and t not in titles:
                titles.append(t)
        return True

    try:
        u.EnumWindows(proc(cb), 0)
    except Exception:
        pass
    return titles[:100]


def load():
    try:
        with open(FILE, encoding="utf-8") as f:
            return DEFAULT | json.load(f)
    except (OSError, ValueError):
        return dict(DEFAULT)


def validate(src, mons):
    """Настройка из окна -> проверенная настройка или ValueError."""
    mode = src.get("mode")
    if mode not in ("monitor", "area", "window"):
        raise ValueError("Неизвестный источник трансляции.")
    out = dict(DEFAULT, mode=mode)
    out["cursor"] = bool(src.get("cursor", True))  # рисовать ли курсор мыши в трансляции
    out["monitor"] = int(src.get("monitor", 0))
    if not 0 <= out["monitor"] < len(mons):
        raise ValueError("Такого монитора нет.")
    if mode == "area":
        m = mons[out["monitor"]]
        x, y, w, h = (int(src.get(k, 0)) for k in ("x", "y", "w", "h"))
        w, h = w // 2 * 2, h // 2 * 2  # кодеку нужны чётные стороны
        if x < 0 or y < 0 or w < 64 or h < 64 or x + w > m["w"] or y + h > m["h"]:
            raise ValueError(f"Область должна помещаться в монитор {m['w']}×{m['h']} и быть не меньше 64×64.")
        out.update(x=x, y=y, w=w, h=h)
    if mode == "window":
        out["window"] = str(src.get("window", "")).strip()[:200]
        if not out["window"]:
            raise ValueError("Выберите окно.")
    return out


def save(src):
    os.makedirs(os.path.dirname(FILE), exist_ok=True)
    with open(FILE, "w", encoding="utf-8") as f:
        json.dump(src, f, ensure_ascii=False)


def grab_args(src, mons, grab, fps):
    """Аргументы ffmpeg для захвата. ddagrab (быстрый, без мерцания курсора) - монитор и область; окно и запасной
    путь, если ddagrab не запустился на этом ПК, - gdigrab."""
    mon = mons[min(src["monitor"], len(mons) - 1)]
    dm = int(bool(src.get("cursor", True)))
    area = src["mode"] == "area"
    if src["mode"] == "window":
        return ["-f", "gdigrab", "-framerate", str(fps), "-draw_mouse", str(dm), "-i", f"title={src['window']}"]
    if grab == "ddagrab":
        opts = f"ddagrab=output_idx={src['monitor']}:framerate={fps}:draw_mouse={dm}"
        if area:
            opts += f":offset_x={src['x']}:offset_y={src['y']}:video_size={src['w']}x{src['h']}"
        return ["-f", "lavfi", "-i", opts + ",hwdownload,format=bgra"]
    x, y = mon["x"] + (src["x"] if area else 0), mon["y"] + (src["y"] if area else 0)
    w, h = (src["w"], src["h"]) if area else (mon["w"], mon["h"])
    return ["-f", "gdigrab", "-framerate", str(fps), "-draw_mouse", str(dm), "-offset_x", str(x), "-offset_y", str(y),
            "-video_size", f"{w}x{h}", "-i", "desktop"]


def label(src, mons):
    if src["mode"] == "window":
        return f"Окно «{src['window']}»"
    n = min(src["monitor"], len(mons) - 1)
    if src["mode"] == "area":
        return f"Область {src['w']}×{src['h']} на мониторе {n + 1}"
    m = mons[n]
    return f"Монитор {n + 1}" + (" (основной)" if m["primary"] else "") + f", {m['w']}×{m['h']}"
