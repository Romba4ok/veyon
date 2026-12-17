"""python test_admin.py - проверка разбора объявлений досок, жестов и номеров кабинетов."""
import os, tempfile

os.environ["APPDATA"] = tempfile.mkdtemp()  # не трогать настоящий ключ админа
from admin import gesture, parse_announce, plate, setup

assert parse_announce(b"CSBOARD:8790:ca:13:Maxon 605") == (8790, "ca", "13", "Maxon 605", "")
assert parse_announce("CSBOARD:8790::9:Доска:2".encode()) == (8790, "", "9", "Доска:2", "")  # двоеточие в имени
assert parse_announce("CSBOARD2:8790:ca:13:a1b2c3:Доска:605".encode()) == (8790, "ca", "13", "Доска:605", "a1b2c3")
assert parse_announce(b"CSBOARD2:8790:ca:13:Maxon") is None
assert parse_announce(b"CSBOARD:8790:ca:Maxon") is None  # старый формат без версии
assert parse_announce(b"SCREENCAST:8765:pc") is None
assert parse_announce(b"CSBOARD:x:ca:13:a") is None

assert gesture(100, 50, 103, 52, 120, 1000, 500) == {"c": "tap", "x": 0.1, "y": 0.1}
g = gesture(100, 50, 600, 50, 10, 1000, 500)
assert g["c"] == "swipe" and g["x2"] == 0.6 and g["ms"] == 50  # короткий свайп не меньше 50 мс
assert gesture(0, 0, 900, 0, 99999, 1000, 500)["ms"] == 3000
assert gesture(100, 50, 101, 50, 800, 1000, 500) == {"c": "tap", "x": 0.1, "y": 0.1, "ms": 800}  # долгое нажатие

assert plate("Кабинет 605") == ("605", "Кабинет")
assert plate("teacher-605") == ("605", "teacher")
assert plate("Актовый зал") == (None, "Актовый зал")
assert plate("POCO M4 Pro") == (None, "POCO M4 Pro")  # цифры модели - не номер кабинета
assert plate("Galaxy A52") == (None, "Galaxy A52")
assert plate("teacher_605") == ("605", "teacher")
assert plate("№ 12 кабинет") == ("12", "кабинет")
assert plate("Maxon AR-65 605") == ("605", "Maxon AR-65")  # номер кабинета - последнее отдельное число

try:  # в adb попадает только настоящий IPv4
    setup({"ip": "1.2.3.4; reboot"})
    raise AssertionError("мусор вместо IP принят")
except ValueError:
    pass
# доска сменила IP: старая запись пропадает, новая остаётся; одноимённые доски на связи остаются обе
import time
import admin
admin.boards.clear()
admin.boards["10.0.0.5"] = admin.Board("10.0.0.5", 8790, "ca", "13", "Кабинет 605")
admin.boards["10.0.0.5"].seen = time.time() - 60
admin.boards["192.168.1.7"] = admin.Board("192.168.1.7", 8790, "ca", "13", "Кабинет 605")
admin.boards["192.168.1.8"] = admin.Board("192.168.1.8", 8790, "ca", "13", "Кабинет 212")
admin.boards["192.168.1.9"] = admin.Board("192.168.1.9", 8790, "ca", "13", "Кабинет 212")
admin.boards["192.168.1.10"] = admin.Board("192.168.1.10", 8790, "ca", "13", "Кабинет 301")
admin.boards["192.168.1.10"].seen = time.time() - 60  # просто выключена: остаётся «офлайн»
assert sorted(b["ip"] for b in admin.state()["boards"]) == ["192.168.1.10", "192.168.1.7", "192.168.1.8", "192.168.1.9"]
admin.boards.clear()

# команды: что уходит на доску (сеть подменяем)
sent = []
real_call = admin.call
admin.call = lambda ip, port, path, timeout=5, **p: sent.append(p)
admin.boards["10.0.0.7"] = admin.Board("10.0.0.7", 8790, "ca", "13", "Кабинет 605")
admin.command({"ip": "10.0.0.7", "c": "type", "t": "Привет"})
admin.command({"ip": "10.0.0.7", "c": "key", "k": "Backspace"})
admin.command({"ip": "10.0.0.7", "c": "wake"})
assert sent == [{"c": "type", "t": "Привет"}, {"c": "key", "kc": "Backspace"}, {"c": "wake"}]
b7 = admin.boards["10.0.0.7"]
assert admin.build(b7, {"c": "msg", "t": "  Урок окончен ", "min": 9999}) == {"c": "msg", "t": "Урок окончен", "min": 600}
assert admin.build(b7, {"c": "msgclear"}) == {"c": "msg", "t": ""}
assert admin.build(b7, {"c": "vol", "v": 150}) == {"c": "vol", "v": 100}
assert admin.build(b7, {"c": "open", "u": "school.ru/page"}) == {"c": "open", "u": "https://school.ru/page"}
for bad in ({"c": "open", "u": "javascript:alert(1)"}, {"c": "open", "u": "file:///sdcard"}, {"c": "launch", "p": "a;rm"},
            {"c": "msg", "t": "   "}):
    try:
        admin.build(b7, bad)
        raise AssertionError(f"{bad} принято")
    except ValueError:
        pass
r = admin.group_run(["10.0.0.7", "10.9.9.9"], {"c": "wake"})
assert r["ok"] == 1 and r["total"] == 1  # неизвестный адрес пропущен
assert all("k" not in p for p in sent)  # параметр "k" занят ключом админа
for bad in ({"c": "key", "k": "F13"}, {"c": "rm"}):
    try:
        admin.command({"ip": "10.0.0.7", **bad})
        raise AssertionError(f"{bad} принято")
    except ValueError:
        pass
admin.stream = type("S", (), {"state": lambda self: {"port": 8765, "name": "teacher-605"}})()
admin.boards["127.0.0.1"] = admin.Board("127.0.0.1", 8790, "ca", "13", "Кабинет 1")
admin.command({"ip": "127.0.0.1", "c": "cast"})
assert sent[-1] == {"c": "cast", "addr": "127.0.0.1:8765", "name": "teacher-605"}  # адрес ПК в сети доски
admin.stream = None
admin.boards.clear()
admin.call = real_call

# подпись запроса: пример, который должен совпасть с Agent.kt (тот же вектор в SignTest.kt)
import hashlib, hmac
p = admin.signed("/cmd", {"c": "type", "t": "Привет мир"}, "00112233445566778899aabbccddeeff")
msg = "/cmd\nc=type&n=" + p["n"] + "&t=Привет мир"
assert p["s"] == hmac.new(b"00112233445566778899aabbccddeeff", msg.encode(), hashlib.sha256).hexdigest()
assert int(admin.signed("/x", {}, "k")["n"]) > int(p["n"])  # номер растёт
assert "k" not in p  # ключ по сети не ходит

# доска сменила IP: запись с тем же id переезжает
admin.seen("10.0.0.1", (8790, "ca", "13", "Доска", "id1"))
admin.seen("10.0.0.2", (8790, "ca", "13", "Доска", "id1"))
assert list(admin.boards) == ["10.0.0.2"]
admin.boards.clear()

# расписание: проверка полей и срабатывание один раз в минуту
import fleet
for bad in ({"time": "25:00", "days": [0], "action": "wake"}, {"time": "19:00", "days": [], "action": "wake"},
            {"time": "19:00", "days": [0], "action": "rm"}, {"time": "19:00", "days": [0], "action": "msg", "text": ""}):
    try:
        fleet.save_task(bad)
        raise AssertionError(f"{bad} принято")
    except ValueError:
        pass
t = fleet.save_task({"time": "19:00", "days": [0, 1, 2, 3, 4], "action": "poweroff", "target": "group:3 этаж"})
assert fleet.describe(t) == "19:00, по будням: выключить — группа «3 этаж»"
mon_19 = time.strptime("2026-11-30 19:00", "%Y-%m-%d %H:%M")  # понедельник
assert [x["id"] for x in fleet.due(mon_19)] == [t["id"]] and fleet.due(mon_19) == []  # второй раз в ту же минуту - нет
assert fleet.due(time.strptime("2026-12-05 19:00", "%Y-%m-%d %H:%M")) == []  # суббота
fleet.delete_task(t["id"])
assert fleet.tasks() == []

# код сопряжения: до сети доходит только 6 цифр
admin.boards["10.0.0.9"] = admin.Board("10.0.0.9", 8790, "", "13", "Кабинет 605")
for bad in ("", "12345", "1234567", "12a456", "123 45x"):
    try:
        admin.pair({"ip": "10.0.0.9", "code": bad})
        raise AssertionError(f"код {bad!r} принят")
    except ValueError:
        pass
try:
    admin.pair({"ip": "10.9.9.9", "code": "123456"})
    raise AssertionError("неизвестное устройство принято")
except LookupError:
    pass
admin.boards.clear()

# API привязанных устройств на заглушке Host: маршруты, токен, проверка входа
import json, threading, urllib.error, urllib.request
from http.server import ThreadingHTTPServer


class StubHost:
    now = staticmethod(lambda: 1000.0)

    def __init__(self):
        self.calls, self.devs = [], [{"dev_id": "d1", "name": "Доска", "perms": ["view"], "online": False}]

    def devices(self): return self.devs
    def control_state(self): return {"dev_id": "d1", "name": "<b>Доска</b>", "since": 1}
    def pairing_state(self): return {"open": True, "code": "123456", "expires": 1300.0, "pending": None}
    def open_pairing(self, temp_hours=None): self.calls.append(("open", temp_hours)); return {"code": "123456", "expires": 1300.0}
    def approve(self, pid): self.calls.append(("approve", pid)); return pid == "p1"
    def deny(self, pid): self.calls.append(("deny", pid)); return pid == "p1"
    def set_perms(self, d, perms): self.calls.append(("perms", d, perms))
    def rename(self, d, name, room=""): self.calls.append(("rename", d, name, room))
    def block(self, d, on=True): self.calls.append(("block", d, on))
    def remove(self, d): self.calls.append(("remove", d))
    def kick(self, d): self.calls.append(("kick", d))
    def stop_control(self): self.calls.append(("stop",))
    def close_pairing(self): self.calls.append(("close",))


srv = ThreadingHTTPServer(("127.0.0.1", 0), admin.Api)
threading.Thread(target=srv.serve_forever, daemon=True).start()


def api(path, body=None, token=admin.TOKEN):
    req = urllib.request.Request(f"http://127.0.0.1:{srv.server_port}{path}", method="POST" if body is not None else "GET",
                                 data=None if body is None else json.dumps(body).encode(), headers={"X-Token": token})
    try:
        with urllib.request.urlopen(req) as r:
            return r.status, json.load(r)
    except urllib.error.HTTPError as e:
        return e.code, json.load(e)


assert api("/api/host") == (200, {"available": False})  # без Host (python admin.py)
assert api("/api/host/kick", {"dev_id": "d1"})[0] == 404 and api("/api/state")[1]["control"] is None
h = admin.host = StubHost()
assert api("/api/host", token="x")[0] == 403 and api("/api/host/kick", {"dev_id": "d1"}, token="x")[0] == 403
st = api("/api/host")[1]
assert st["available"] and st["perms"][0] == "view" and "control" in st["perms"] and st["devices"] == h.devs and st["now"] == 1000.0
assert api("/api/state")[1]["control"]["name"] == "<b>Доска</b>"  # окно выводит его через textContent
assert api("/api/host/pair/open", {"temp_hours": 4}) == (200, {"code": "123456", "expires": 1300.0})
assert api("/api/host/pair/open", {"temp_hours": 0})[0] == 400 and api("/api/host/pair/open", {"temp_hours": "x"})[0] == 400
assert api("/api/host/pair/approve", {"pair_id": "p1"})[0] == 200 and api("/api/host/pair/approve", {"pair_id": "zz"})[0] == 404
assert api("/api/host/pair/deny", {"pair_id": "p1"})[0] == 200
assert api("/api/host/perms", {"dev_id": "d1", "perms": ["view", "audio"]})[0] == 200
assert api("/api/host/perms", {"dev_id": "d1", "perms": ["root"]})[0] == 400  # чужое право не доходит до Host
assert api("/api/host/perms", {"dev_id": "d1", "perms": "view"})[0] == 400
assert api("/api/host/perms", {"dev_id": "nope", "perms": []})[0] == 404
assert api("/api/host/rename", {"dev_id": "d1", "name": " Каб ", "room": "605"})[0] == 200
assert api("/api/host/rename", {"dev_id": "d1", "name": "  "})[0] == 400
assert api("/api/host/block", {"dev_id": "d1", "on": False})[0] == 200
assert api("/api/host/kick", {"dev_id": "d1"})[0] == 200 and api("/api/host/remove", {"dev_id": "d1"})[0] == 200
assert api("/api/host/remove", {"dev_id": "nope"})[0] == 404
assert api("/api/host/control/stop", {})[0] == 200 and api("/api/host/pair/close", {})[0] == 200
assert h.calls == [("open", 4), ("approve", "p1"), ("approve", "zz"), ("deny", "p1"), ("perms", "d1", ["view", "audio"]),
                   ("rename", "d1", "Каб", "605"), ("block", "d1", False), ("kick", "d1"), ("remove", "d1"), ("stop",), ("close",)], h.calls
admin.host = None
print("ok")
