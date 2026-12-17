"""python test_inputctl.py - проверка inputctl без реального ввода (SendInput подменён заглушкой)."""
import ctypes, sys, time

import inputctl as ic
from inputctl import Controller

assert ctypes.sizeof(ic.INPUT) in (40, 28)  # размер INPUT совпадает с системным (x64 / x86)
for _ in range(2):  # повторный вызов SetProcessDpiAwareness не бросает
    try:
        ctypes.windll.shcore.SetProcessDpiAwareness(2)
    except Exception as e:
        raise AssertionError(e)

sent = []


def make(vs=(0, 0, 1920, 1080), fail=False):
    sent.clear()

    def sender(recs):
        if fail:
            return 0
        sent.append(list(recs))
        return len(recs)
    c = Controller(sender=sender, vscreen=lambda: vs)
    return c


def abs_of(rec):
    return rec.mi.dx, rec.mi.dy


MV = ic.MOVE | ic.ABS | ic.VDESK


def move(c, x, y):
    sent.clear()
    assert c.apply([{"t": "move", "x": x, "y": y}]) == 1
    r = sent[0][0]
    assert r.mi.dwFlags == MV
    return abs_of(r)


# --- маппинг: один монитор ---
c = make()
c.open({"x": 0, "y": 0, "w": 1920, "h": 1080})
assert move(c, 0, 0) == (0, 0)
assert move(c, 1, 1) == (65535, 65535)
assert move(c, 0.5, 0.5) == (round(960 * 65535 / 1919), round(540 * 65535 / 1079))

# --- монитор справа от основного (виртуальный 0..3840) ---
c = make((0, 0, 3840, 1080))
c.open({"x": 1920, "y": 0, "w": 1920, "h": 1080})
assert move(c, 0, 0) == (round(1920 * 65535 / 3839), 0)
assert move(c, 1, 1) == (65535, 65535)

# --- монитор со смещением, отрицательный x (слева от основного) ---
c = make((-1920, 0, 3840, 1080))
c.open({"x": -1920, "y": 0, "w": 1920, "h": 1080})
assert move(c, 0, 0) == (0, 0)
assert move(c, 1, 0.5)[0] == round(1920 * 65535 / 3839)  # правый край области = px 0
c.open({"x": 0, "y": 0, "w": 1920, "h": 1080})  # основной при этом же виртуальном экране
assert move(c, 0, 0) == (round(1920 * 65535 / 3839), 0)
# отрицательный y (монитор над основным)
c = make((0, -1080, 1920, 2160))
c.open({"x": 0, "y": -1080, "w": 1920, "h": 1080})
assert move(c, 0.5, 0)[1] == 0

# --- область (region) внутри монитора ---
c = make()
c.open({"x": 100, "y": 200, "w": 800, "h": 600})
assert move(c, 0, 0) == (round(100 * 65535 / 1919), round(200 * 65535 / 1079))
assert move(c, 1, 1) == (round(900 * 65535 / 1919), round(800 * 65535 / 1079))

# --- вне области: отбрасывается, не клампится ---
for bad in [(-0.01, 0.5), (0.5, 1.01), (2, 2), ("a", 0), (None, 0), (float("nan"), 0), (float("inf"), 0), (True, 0.5)]:
    sent.clear()
    assert c.apply([{"t": "move", "x": bad[0], "y": bad[1]}]) == 0 and not sent, bad
sent.clear()
assert c.apply([{"t": "down", "b": "l", "x": 1.5, "y": 0.5}]) == 0 and not sent and not c._btns

# --- down/up парность и release_all ---
c = make()
c.open({"x": 0, "y": 0, "w": 1920, "h": 1080})
assert c.apply([{"t": "down", "b": "l", "x": .5, "y": .5}, {"t": "down", "b": "r", "x": .5, "y": .5},
                {"t": "key", "vk": "CTRL", "down": True}, {"t": "key", "vk": "a", "down": True}]) == 4
assert c._btns == ["l", "r"] and c._keys == ["CTRL", "A"]
assert c.apply([{"t": "down", "b": "l", "x": .5, "y": .5}]) == 0  # повторный down той же кнопки
assert c.apply([{"t": "up", "b": "r", "x": .5, "y": .5}, {"t": "key", "vk": "A", "down": False}]) == 2
assert c.apply([{"t": "up", "b": "r", "x": .5, "y": .5}, {"t": "key", "vk": "A", "down": False}]) == 0  # нечего отпускать
sent.clear()
c.release_all()
flat = [r for g in sent for r in g]
assert len(flat) == 2  # ровно то, что зажато: левая кнопка и CTRL
assert flat[0].type == 0 and flat[0].mi.dwFlags == ic.LUP
assert flat[1].type == 1 and flat[1].ki.wVk == 0x11 and flat[1].ki.dwFlags == ic.KUP
sent.clear()
c.release_all()
c.close()
assert not sent  # повторный release_all ничего не шлёт
assert c.apply([{"t": "hb"}]) == 0  # после close событий не принимаем

# up вне области отпускает кнопку без перемещения
c = make()
c.open({"x": 0, "y": 0, "w": 100, "h": 100})
c.apply([{"t": "down", "b": "m", "x": .5, "y": .5}])
sent.clear()
assert c.apply([{"t": "up", "b": "m", "x": 5, "y": 5}]) == 1
assert len(sent[0]) == 1 and sent[0][0].mi.dwFlags == ic.MUP and not c._btns

# close отпускает
c.apply([{"t": "down", "b": "r", "x": .1, "y": .1}, {"t": "key", "vk": "SHIFT", "down": True}])
sent.clear()
c.close()
assert len(sent[0]) == 2 and not c._btns and not c._keys

# --- click ---
c = make()
c.open({"x": 0, "y": 0, "w": 100, "h": 100})
sent.clear()
assert c.apply([{"t": "click", "b": "l", "x": .5, "y": .5, "n": 2}]) == 1
assert [r.mi.dwFlags for r in sent[0]] == [MV, ic.LDOWN, ic.LUP, ic.LDOWN, ic.LUP]
assert c.apply([{"t": "click", "b": "l", "x": .5, "y": .5, "n": 3}, {"t": "click", "b": "m", "x": .5, "y": .5}]) == 0

# --- scroll ---
sent.clear()
assert c.apply([{"t": "scroll", "dy": -120, "dx": 0}, {"t": "scroll", "dy": 99999, "dx": -5000}, {"t": "scroll", "dy": 0}]) == 2
assert sent[0][0].mi.dwFlags == ic.WHEEL and ctypes.c_long(sent[0][0].mi.mouseData).value == -120
assert ctypes.c_long(sent[1][0].mi.mouseData).value == 1200
assert sent[1][1].mi.dwFlags == ic.HWHEEL and ctypes.c_long(sent[1][1].mi.mouseData).value == -1200

# --- клавиши, combo ---
sent.clear()
assert c.apply([{"t": "combo", "keys": ["CTRL", "C"]}, {"t": "combo", "keys": ["ALT", "F4"]}, {"t": "combo", "keys": ["WIN", "D"]}]) == 3
r = sent[0]
assert [(x.ki.wVk, x.ki.dwFlags) for x in r] == [(0x11, 0), (0x43, 0), (0x43, ic.KUP), (0x11, ic.KUP)]
assert c.apply([{"t": "key", "vk": "RIGHT", "down": True}]) == 1 and sent[-1][0].ki.dwFlags == ic.KEXT
c.release_all()
for bad in [{"t": "combo", "keys": ["CTRL", "ALT", "DELETE"]}, {"t": "combo", "keys": ["WIN", "L"]},
            {"t": "combo", "keys": ["win", "l"]}, {"t": "combo", "keys": ["F13"]}, {"t": "combo", "keys": []},
            {"t": "combo", "keys": "CTRL"}, {"t": "combo", "keys": ["A", "A"]}, {"t": "combo", "keys": list("ABCDE")},
            {"t": "key", "vk": "WIN", "down": True}, {"t": "key", "vk": "F13", "down": True},
            {"t": "key", "vk": "VOLUME_UP", "down": True}, {"t": "key", "vk": "A"}, {"t": "key", "vk": 65, "down": True}]:
    sent.clear()
    assert c.apply([bad]) == 0 and not sent, bad
# Ctrl+Alt зажаты по одной, затем DELETE - тоже запрещено
c.apply([{"t": "key", "vk": "CTRL", "down": True}, {"t": "key", "vk": "ALT", "down": True}])
assert c.apply([{"t": "key", "vk": "DELETE", "down": True}, {"t": "combo", "keys": ["DELETE"]}]) == 0
c.release_all()

# --- text ---
sent.clear()
assert c.apply([{"t": "text", "s": "Aя\n\t\x01"}]) == 1
r = sent[0]
assert (r[0].ki.dwFlags, r[0].ki.wScan) == (ic.KUNI, ord("A")) and r[3].ki.dwFlags == ic.KUNI | ic.KUP
assert r[4].ki.wVk == 0x0D and r[6].ki.wVk == 0x09 and len(r) == 8  # \x01 отброшен
sent.clear()
assert c.apply([{"t": "text", "s": "\U0001F600"}]) == 1 and len(sent[0]) == 4  # суррогатная пара
sent.clear()
assert c.apply([{"t": "text", "s": "x" * 200}]) == 1
assert c.apply([{"t": "text", "s": "x" * 201}, {"t": "text", "s": ""}, {"t": "text", "s": "\x01\x02"}, {"t": "text", "s": 5}]) == 0

# --- мусор ---
sent.clear()
junk = [None, 5, "move", [], {}, {"t": "zzz"}, {"t": 1}, {"t": ["move"]}, {"t": "move"}, {"t": "down"}, {"t": "down", "b": "x", "x": .5, "y": .5},
        {"t": "scroll", "dy": "a"}, {"t": "scroll"}, {"t": "text"}]
assert c.apply(junk) == 0 and not sent
assert c.apply(None) == 0 and c.apply({"t": "hb"}) == 0
assert c.apply([{"t": "hb"}]) == 1 and not sent  # hb ничего не шлёт

# --- last_activity, простой ---
idle = []
c = make()
c.on_idle = lambda: idle.append(1)
c.open({"x": 0, "y": 0, "w": 100, "h": 100})
c.apply([{"t": "key", "vk": "SHIFT", "down": True}])
t0 = c.last_activity
time.sleep(0.01)
c.apply([{"t": "hb"}])
assert c.last_activity > t0
assert not c.check_idle(5)
c.last_activity -= 10
sent.clear()
assert c.check_idle(5) and idle == [1] and sent and not c._keys
t1 = c.last_activity = time.monotonic() - 3
c.apply([{"t": "zzz"}])  # мусор сеанс не продлевает
assert c.last_activity == t1

# --- отказ SendInput (UAC): не применено, состояние не меняется ---
c = make(fail=True)
c.open({"x": 0, "y": 0, "w": 100, "h": 100})
assert c.apply([{"t": "down", "b": "l", "x": .5, "y": .5}, {"t": "key", "vk": "A", "down": True}, {"t": "move", "x": .1, "y": .1}]) == 0
assert not c._btns and not c._keys

# --- bad rect ---
try:
    make().open({"x": 0, "y": 0, "w": 0, "h": 10})
    raise SystemExit("bad rect accepted")
except ValueError:
    pass

print("OK")
