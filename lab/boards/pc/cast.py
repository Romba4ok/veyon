"""Окна «Транслировать» (сценарий B: ПК сам включает показ на досках) и «Файлы» (ПК -> доска). Логика без HTML.

Caster: выбор привязанных досок, команда /h/cast, сеансы, список подключённых, остановка. Каждый запрос к доске
подписывает Host (host.outbound): ключ K доски в этот модуль не попадает.
Share: очередь отправки файлов на /h/files/put и история (в обе стороны). Принимаются только файлы, выбранные
пользователем в диалоге на самом ПК (токен выдаёт pick); путь от окна или от доски сервер не принимает.
Всё, что связано с сетью, подменяется в тестах (get, put, chooser)."""
import hashlib, itertools, json, os, secrets, threading, time
from concurrent.futures import ThreadPoolExecutor

import host as hostmod

CONNECT_WAIT = 20  # с: после /h/cast доска должна сама открыть /stream
GONE_AFTER = 8  # с без соединения у уже показывавшей доски: меньше - это смена качества, доска переподключается
SHARE_RATE = 1_500_000  # байт/с: потолок отправки файла, пока кто-то смотрит трансляцию (не душим картинку)
HISTORY = 300
RESULT_TTL = 90


def _write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path + ".tmp", "w", encoding="utf-8") as f:
        json.dump(data, f, ensure_ascii=False)
    os.replace(path + ".tmp", path)


def _read(path, default):
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


# ---------- трансляция на доски ----------

class Caster:
    """host - host.Host; boards() - объявившиеся доски (admin.Board: id, ip, port, status()); stream - server.Stream."""
    def __init__(self, host, boards, stream, dir, get=None):
        self.host, self.boards, self.stream = host, boards, stream
        self.get = get or hostmod.board_get
        host.temp_keep = lambda: set(self.granted)  # sweep Host не должен снять право у идущей трансляции
        self.file = os.path.join(dir, "cast.json")
        self.lock = threading.RLock()
        self.sess = {}  # dev_id -> показ, начатый отсюда: {t, live, gone}
        self.granted = set()  # доски, которым право control выдано здесь на время трансляции (постоянные права не трогаем)
        self.results = {}  # dev_id -> {ok, error, t}: чем кончилась последняя команда
        self.p = {"remember": False, "dev_ids": [], "control": False} | {
            k: v for k, v in _read(self.file, {}).items() if k in ("remember", "dev_ids", "control")}
        if not self.p["remember"]:
            self.p |= {"dev_ids": [], "control": False}

    # --- доски назначения ---
    def rows(self):
        """Привязанные доски: статус онлайн - по их объявлениям в сети; выбрать можно только онлайн-доску с правом «Просмотр»."""
        bmap = {b.id: b for b in self.boards() if b.id}
        viewing = {v["dev_id"] for v in self.stream.viewers()}
        out = []
        for d in self.host.devices():
            b = bmap.get(d["dev_id"])
            kind = b.status()[0] if b else "off"
            reason = ("Заблокирована" if d.get("blocked") else
                      "Нет в сети" if kind == "off" else
                      "Выключено право «Просмотр экрана» (раздел «Привязанные устройства»)" if "view" not in d["perms"] else "")
            out.append({"dev_id": d["dev_id"], "name": d["name"], "room": d.get("room", ""), "model": d.get("model", ""),
                        "ip": b.ip if b else d.get("last_ip", ""), "port": b.port if b else 0, "last_seen": d.get("last_seen", 0),
                        "perms": d["perms"], "blocked": bool(d.get("blocked")), "temp": bool(d.get("temp")), "expires": d.get("expires"),
                        "kind": kind, "online": kind != "off", "viewing": d["dev_id"] in viewing,
                        "selectable": not reason, "reason": reason})
        return out

    # --- начать ---
    def start(self, dev_ids, control=False):
        """Команда /h/cast на каждую выбранную доску параллельно. Возвращает результат по каждой."""
        ids = list(dict.fromkeys(str(d) for d in dev_ids))[:50]
        if not ids:
            raise ValueError("Выберите хотя бы одну доску.")
        rows = {r["dev_id"]: r for r in self.rows()}

        def one(d):
            r = rows.get(d)
            if not r:
                return self._result(d, "", False, "Устройство не привязано: возможно, привязка уже отозвана.")
            if not r["selectable"]:
                return self._result(d, r["name"], False, r["reason"])
            granted = False
            try:
                self.host.verify_board(d, r["ip"], r["port"], self.get)  # §2а: по адресу отвечает именно эта доска
                if control and "control" not in r["perms"]:  # управление - на время трансляции: снимется, когда доска уйдёт
                    self.granted.add(d)  # раньше, чем право: sweep не должен успеть его снять
                    granted = self.host.grant_temp_control(d)
                a = f"{r['ip']}:{r['port']}"
                code, text = self.get(r["ip"], r["port"], "/h/cast", self.host.outbound(d, "/h/cast", a, {"p": self.stream.port}))
                err = "" if code == 200 else hostmod.board_reason(code, text)
            except hostmod.BoardError as e:
                err = e.text
            except KeyError:
                err = "Устройство не привязано: возможно, привязка уже отозвана."
            if err:
                if granted:
                    self._revoke(d)
                return self._result(d, r["name"], False, err)
            with self.lock:
                self.sess[d] = {"t": time.time(), "live": False, "gone": None}
            self.host.log("device", f"Трансляция на «{r['name']}» запущена с ПК")
            return self._result(d, r["name"], True, "")

        with ThreadPoolExecutor(min(8, len(ids))) as ex:
            return list(ex.map(one, ids))

    def _result(self, dev_id, name, ok, error):
        with self.lock:
            self.results[dev_id] = {"ok": ok, "error": error, "t": time.time()}
        return {"dev_id": dev_id, "name": name, "ok": ok, "error": error}

    def _revoke(self, dev_id):
        self.granted.discard(dev_id)
        self.host.drop_temp_control(only=dev_id)  # снимает только выданное трансляцией (признак temp_control в записи)

    def _end(self, dev_id):  # под lock
        self.sess.pop(dev_id, None)
        if dev_id in self.granted:
            self._revoke(dev_id)

    # --- раз в секунду ---
    def tick(self):
        now, live = time.time(), {v["dev_id"] for v in self.stream.viewers()}
        with self.lock:
            for d, s in list(self.sess.items()):
                if d in live:
                    s["live"], s["gone"] = True, None
                elif s["live"]:
                    s["gone"] = s["gone"] or now
                    if now - s["gone"] > GONE_AFTER:
                        self._end(d)
                elif now - s["t"] > CONNECT_WAIT:
                    self.results[d] = {"ok": False, "t": now, "error":
                                       "Доска приняла команду, но не подключилась к трансляции за 20 секунд. "
                                       "Проверьте на доске настройки приложения и брандмауэр ПК (порты 8765–8784)."}
                    self._end(d)
            for d in [d for d, r in self.results.items() if now - r["t"] > RESULT_TTL]:
                del self.results[d]

    # --- активная трансляция ---
    def active(self):
        devs = {d["dev_id"]: d for d in self.host.devices()}
        live = {v["dev_id"]: v for v in self.stream.viewers()}
        out = []
        with self.lock:
            sess = dict(self.sess)
        for d in list(live) + [d for d in sess if d not in live]:
            dev, v, s = devs.get(d), live.get(d), sess.get(d)
            if not dev:
                continue
            out.append({"dev_id": d, "name": dev["name"], "room": dev.get("room", ""), "state": "live" if v else "connecting",
                        "since": v["since"] if v else s["t"], "kbps": v["kbps"] if v else 0,
                        "audio": "audio" in dev["perms"], "control": "control" in dev["perms"],
                        "via": "cast" if s else "board", "temp_control": d in self.granted})
        return out

    # --- остановить ---
    def stop(self, dev_id=None):
        """Одной доске или (dev_id=None) всем: /h/stop, затем закрыть соединение. Доска без связи всё равно отключается от ПК."""
        devs = {d["dev_id"]: d for d in self.host.devices()}
        with self.lock:
            ids = [dev_id] if dev_id else list(dict.fromkeys([v["dev_id"] for v in self.stream.viewers()] + list(self.sess)))
        bmap = {b.id: b for b in self.boards() if b.id}

        def one(d):
            dev, b, err = devs.get(d), bmap.get(d), ""
            if not dev:
                return {"dev_id": d, "name": "", "ok": False, "error": "Устройство не привязано."}
            if not b:
                err = "Доска не в сети: соединение закрыто, но команду остановки она не получила."
            else:
                try:
                    code, text = self.get(b.ip, b.port, "/h/stop", self.host.outbound(d, "/h/stop", f"{b.ip}:{b.port}"))
                    err = "" if code == 200 else hostmod.board_reason(code, text)
                except hostmod.BoardError as e:
                    err = e.text
            self.host.kick(d)
            with self.lock:
                self._end(d)
                self.results.pop(d, None)
            return {"dev_id": d, "name": dev["name"], "ok": not err, "error": err}

        with ThreadPoolExecutor(min(8, max(1, len(ids)))) as ex:
            res = list(ex.map(one, ids))
        if not dev_id:
            self.stream.set({"paused": False})
        return res

    # --- параметры ---
    def set_control(self, on, dev_ids):
        """«Разрешить управление этим ПК» на ходу. Включает право control у досок и помнит, что выдало его само;
        выключение снимает только выданное здесь (право, включённое вручную в «Привязанные устройства», остаётся)
        и сразу рвёт сеанс управления."""
        devs = {d["dev_id"]: d for d in self.host.devices()}
        for d in dict.fromkeys(str(x) for x in dev_ids):
            dev = devs.get(d)
            if not dev:
                continue
            with self.lock:
                if on and "control" not in dev["perms"]:
                    self.granted.add(d)
                    self.host.grant_temp_control(d)
                    self.sess.setdefault(d, {"t": time.time(), "live": True, "gone": None})  # чтобы право снялось, когда доска уйдёт
                elif not on and d in self.granted:
                    self._revoke(d)

    def prefs(self):
        st = self.stream.state()
        return {"remember": self.p["remember"], "dev_ids": self.p["dev_ids"], "control": self.p["control"],
                "quality": "auto" if st["fixed"] is None else st["fixed"], "sound": st["sound"], "cursor": st["cursor"]}

    def set_prefs(self, body):
        """Параметры из окна. Качество, звук, курсор и пауза относятся ко всей трансляции и применяются сразу;
        с «Запоминать параметры» всё, кроме паузы, сохраняется в cast.json и поднимается при запуске программы."""
        if "remember" in body:
            self.p["remember"] = bool(body["remember"])
        if "dev_ids" in body:
            if not isinstance(body["dev_ids"], list):
                raise ValueError("Неверный список досок.")
            self.p["dev_ids"] = [str(d) for d in body["dev_ids"]][:500]
        if "control" in body:
            self.p["control"] = bool(body["control"])
            self.set_control(self.p["control"], [a["dev_id"] for a in self.active()])
        self.stream.set({k: body[k] for k in ("quality", "sound", "cursor", "paused") if k in body})
        self.save()

    def save(self):
        pr = self.prefs()
        _write(self.file, pr if pr["remember"] else {"remember": False})

    def boot(self):
        """Запуск программы: вернуть сохранённые качество, звук и курсор."""
        s = _read(self.file, {})
        if s.get("remember"):
            self.stream.set({k: s[k] for k in ("quality", "sound", "cursor") if k in s})

    def state(self):
        st = self.stream.state()
        return {"available": True, "now": time.time(), "devices": self.rows(), "active": self.active(),
                "results": dict(self.results), "prefs": self.prefs(), "control": self.host.control_state(),
                "stream": {k: st[k] for k in ("viewers", "live", "paused", "level", "fixed", "sound", "cursor", "levels",
                                              "source_label", "source", "quality", "address")}}


# ---------- файлы ПК -> доска ----------

def choose_files():
    """Диалог выбора файлов Windows (tkinter из стандартной поставки). Пути возвращаются только серверу."""
    import tkinter
    from tkinter import filedialog
    root = tkinter.Tk()
    root.withdraw()
    root.attributes("-topmost", True)  # иначе диалог прячется за окном программы
    try:
        return list(filedialog.askopenfilenames(parent=root, title="Выберите файлы для отправки на доски"))
    finally:
        root.destroy()


def monitor_thumb(m, width=320):
    """Миниатюра монитора (JPEG): один снимок экрана средствами Pillow, ffmpeg не нужен."""
    import io
    from PIL import ImageGrab
    im = ImageGrab.grab(bbox=(m["x"], m["y"], m["x"] + m["w"], m["y"] + m["h"]), all_screens=True).convert("RGB")
    im.thumbnail((width, width))
    out = io.BytesIO()
    im.save(out, "JPEG", quality=70)
    return out.getvalue()


ACTIVE = ("queued", "hashing", "sending")


class Share:
    def __init__(self, host, boards, stream, dir, put=None, chooser=None, get=None):
        self.host, self.boards, self.stream = host, boards, stream
        self.put, self.chooser, self.get = put or hostmod.board_put, chooser or choose_files, get or hostmod.board_get
        self.file = os.path.join(dir, "share_history.json")
        self.hist = _read(self.file, [])[-HISTORY:]
        self.picked, self.jobs = {}, []  # token -> файл, выбранный в диалоге; задания очереди
        self.ids = itertools.count(1)
        self.cv, self.dialog = threading.Condition(), threading.Lock()
        self._rt, self._rv = 0.0, 0
        threading.Thread(target=self._worker, daemon=True).start()

    # --- выбор файлов ---
    def pick(self):
        """Диалог выбора на ПК -> [{token, name, size}]. Путь остаётся на сервере."""
        if not self.dialog.acquire(blocking=False):
            raise ValueError("Диалог выбора файлов уже открыт.")
        try:
            try:
                paths = self.chooser()
            except ImportError:
                raise ValueError("В этой сборке нет диалога выбора файлов.") from None
        finally:
            self.dialog.release()
        out = []
        for p in paths:
            if not os.path.isfile(p):
                continue
            t = secrets.token_hex(6)
            self.picked[t] = {"path": p, "name": os.path.basename(p), "size": os.path.getsize(p), "sha": None}
            out.append({"token": t, "name": self.picked[t]["name"], "size": self.picked[t]["size"]})
        while len(self.picked) > 500:  # забытые выборы не копим
            self.picked.pop(next(iter(self.picked)))
        return out

    def unpick(self, token):
        with self.cv:
            if not any(j["token"] == token for j in self.jobs):
                self.picked.pop(str(token), None)

    # --- отправка ---
    def send(self, tokens, dev_ids):
        """Ставит в очередь каждый файл на каждую доску. Доски без права «files_get» пропускаются с причиной."""
        files = [str(t) for t in tokens if str(t) in self.picked][:200]
        if not files:
            raise ValueError("Выберите файлы.")
        ids = list(dict.fromkeys(str(d) for d in dev_ids))[:50]
        if not ids:
            raise ValueError("Выберите доски.")
        devs = {d["dev_id"]: d for d in self.host.devices()}
        skipped, queued = [], 0
        for d in ids:
            dev = devs.get(d)
            err = ("Устройство не привязано." if not dev else "Заблокирована." if dev.get("blocked") else
                   "Выключено право «Получение файлов» (раздел «Привязанные устройства»)." if "files_get" not in dev["perms"] else "")
            if err:
                skipped.append({"dev_id": d, "name": dev["name"] if dev else "", "error": err})
                continue
            for t in files:
                with self.cv:
                    e = self.picked[t]
                    self.jobs.append({"id": next(self.ids), "token": t, "name": e["name"], "size": e["size"], "dev_id": d,
                                      "board": dev["name"], "status": "queued", "done": 0, "error": "", "cancel": False,
                                      "t": time.time()})
                    self.cv.notify()
                queued += 1
        return {"queued": queued, "skipped": skipped}

    def cancel(self, job_id=None):
        """Одно задание или (None) все. Ждущее снимается сразу, идущее обрывается на ближайшем куске."""
        with self.cv:
            for j in list(self.jobs):
                if job_id is None or j["id"] == job_id:
                    j["cancel"] = True
                    if j["status"] == "queued":
                        self._finish(j, "cancelled", "Отменено")

    def _rate(self):
        now = time.monotonic()
        if now - self._rt > 1:
            self._rt, self._rv = now, SHARE_RATE if self.stream.viewers() else 0
        return self._rv

    def _worker(self):
        while True:
            with self.cv:
                job = next((j for j in self.jobs if j["status"] == "queued"), None)
                if not job:
                    self.cv.wait()
                    continue
                job["status"] = "hashing"
            try:
                self._do(job)
            except Exception as e:  # задание не должно ронять очередь
                with self.cv:
                    if job in self.jobs:
                        self._finish(job, "error", f"Ошибка: {e}")

    def _sha(self, e, job):
        st = os.stat(e["path"])
        if e["sha"] and e["sha"][1:] == (st.st_size, st.st_mtime_ns):
            return e["sha"][0]
        h, left = hashlib.sha256(), st.st_size
        with open(e["path"], "rb") as f:
            while left:
                if job["cancel"]:
                    raise hostmod.Cancelled()
                b = f.read(min(1 << 20, left))
                if not b:
                    raise OSError("файл изменился")
                h.update(b)
                left -= len(b)
        e["sha"] = (h.hexdigest(), st.st_size, st.st_mtime_ns)
        return e["sha"][0]

    def _do(self, job):
        e = self.picked.get(job["token"])
        try:
            if not e:
                raise hostmod.BoardError(0, "Файл больше не выбран. Выберите его заново.")
            sha = self._sha(e, job)
            size = e["sha"][1]
            dev = next((d for d in self.host.devices() if d["dev_id"] == job["dev_id"]), None)
            b = next((b for b in self.boards() if b.id == job["dev_id"]), None)
            if not dev or dev.get("blocked") or "files_get" not in dev["perms"]:
                raise hostmod.BoardError(0, "У доски нет права «Получение файлов».")
            if not b or b.status()[0] == "off":
                raise hostmod.BoardError(0, "Доска не в сети.")
            job["size"], job["status"], job["done"] = size, "sending", 0
            self.host.verify_board(job["dev_id"], b.ip, b.port, self.get)  # один hello на передачу, до отправки тела
            signed = self.host.outbound(job["dev_id"], "/h/files/put", f"{b.ip}:{b.port}", {"name": e["name"], "size": size, "sha": sha})
            with open(e["path"], "rb") as f:
                code, text = self.put(b.ip, b.port, "/h/files/put", signed, f, size,
                                      progress=lambda n: job.__setitem__("done", n),
                                      cancelled=lambda: job["cancel"], rate=self._rate)
            res = ("done", "") if code == 200 else ("error", hostmod.board_reason(code, text))
        except hostmod.Cancelled:
            res = ("cancelled", "Отменено")
        except hostmod.BoardError as ex:
            res = ("error", ex.text)
        except OSError as ex:
            res = ("error", f"Не удалось прочитать файл: {ex}")
        with self.cv:
            self._finish(job, *res)

    def _finish(self, job, status, error):  # под cv
        if job not in self.jobs:
            return
        self.jobs.remove(job)
        if not any(j["token"] == job["token"] for j in self.jobs):
            self.picked.pop(job["token"], None)
        self._record(job["name"], job["size"], "out", job["board"], status, error)
        self.host.log("files", f"Файл «{job['name']}» -> «{job['board']}»: " + {"done": "отправлен", "cancelled": "отменён"}.get(status, error))

    # --- история ---
    def _record(self, name, size, direction, board, status, error=""):
        self.hist.append({"t": time.time(), "name": name, "size": size, "dir": direction, "board": board, "status": status, "error": error})
        del self.hist[:-HISTORY]
        try:
            _write(self.file, self.hist)
        except OSError:
            pass

    def record_in(self, dev, name, size):
        """Файл доска -> ПК принят (вызывает Host.put_file)."""
        self._record(name, size, "in", dev["name"], "done")

    def state(self):
        with self.cv:
            jobs = [{k: j[k] for k in ("id", "name", "size", "board", "status", "done")} for j in self.jobs]
        return {"jobs": jobs, "history": self.hist[-100:][::-1], "limit": SHARE_RATE, "limited": bool(self._rv),
                "folder": os.path.dirname(hostmod.receive_dir("x"))}

    def open_received(self):
        folder = os.path.dirname(hostmod.receive_dir("x"))
        os.makedirs(folder, exist_ok=True)
        os.startfile(folder)
