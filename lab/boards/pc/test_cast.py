"""python pc/test_cast.py - окна «Транслировать» и «Файлы»: подпись запросов к доске, отправитель файлов,
выбор досок, сеансы, пауза и качество в server.py. Доска - заглушка: свой HTTP-сервер, который проверяет подпись
независимо от host.py (как Agent.kt: параметр h, ключ K, окно номеров n)."""
import hashlib, hmac, http.client, io, json, os, shutil, sys, tempfile, threading, time, unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qsl, quote, urlencode, urlsplit

import test_host as T  # готовит окружение (APPDATA во временной папке) и помощники сопряжения
import cast, host
from cast import Caster, Share

ROOT = T.ROOT
WINDOW = 120_000_000


class StubBoard:
    """Агент доски: принимает /h/cast, /h/stop, /h/files/put. Подпись считает сам: canon из раскодированных параметров."""
    def __init__(self, keys):
        self.keys, self.maxn, self.seen = keys, {}, set()
        self.calls, self.hellos, self.files, self.force, self.impostor = [], [], [], None, False  # force = (код, текст) - следующий ответ
        outer = self

        class H(BaseHTTPRequestHandler):
            def log_message(s, *a):
                pass

            def handle_any(s):
                u = urlsplit(s.path)
                params = dict(parse_qsl(u.query, keep_blank_values=True))
                n = int(s.headers.get("Content-Length") or 0)
                body = s.rfile.read(n) if n else b""  # честный агент дочитывает тело и отвечает
                code, text = outer.handle(s.command, u.path, params, io.BytesIO(body), len(body))
                if code == 0:  # доска оборвала соединение, не ответив
                    s.close_connection = True
                    return
                body = text.encode()
                try:
                    s.send_response(code)
                    s.send_header("Content-Length", str(len(body)))
                    s.end_headers()
                    s.wfile.write(body)
                except OSError:
                    pass  # клиент ушёл (отмена передачи)

            do_GET = do_POST = handle_any

        self.srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.srv.daemon_threads = True
        self.port = self.srv.server_address[1]
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def close(self):
        self.srv.shutdown()
        self.srv.server_close()

    def verified(self, path, params):
        key = self.keys.get(params.get("h", ""))
        if not key or not params.get("n", "").isdigit():
            return False
        canon = path + "\n" + "&".join(f"{k}={params[k]}" for k in sorted(params) if k != "s")
        if not hmac.compare_digest(hmac.new(key.encode(), canon.encode(), hashlib.sha256).hexdigest(), params.get("s", "")):
            return False
        h, n = params["h"], int(params["n"])
        if n <= self.maxn.get(h, 0) - WINDOW or n in self.seen:
            return False
        self.seen.add(n)
        self.maxn[h] = max(self.maxn.get(h, 0), n)
        return True

    def handle(self, method, path, params, rfile, n):
        if not self.verified(path, params):
            return 403, "bad sig"
        if params.get("a") != f"127.0.0.1:{self.port}":
            return 403, "bad addr"  # §2а: подпись привязана к адресу этого агента
        if path == "/h/hello":
            self.hellos.append(params)
            c, a = params["c"], params["a"]
            key = "00" * 32 if self.impostor else self.keys[params["h"]]  # подмена: ключа K нет
            x = hmac.new(key.encode(), f"board|{c}|{a}".encode(), hashlib.sha256).hexdigest()
            return 200, json.dumps({"x": x})
        self.calls.append((path, params))
        if self.force:
            code, text = self.force
            self.force = None
            if code:  # как честный агент: сначала дочитать тело, потом отказать
                rfile.read(n)
            return code, text
        if path in ("/h/cast", "/h/stop"):
            return 200, "ok"
        if path == "/h/files/put" and method == "POST":
            if n != int(params["size"]):
                return 400, "bad request"
            data = b""
            while len(data) < n:
                b = rfile.read(min(65536, n - len(data)))
                if not b:
                    return 500, "receive failed"
                data += b
            if hashlib.sha256(data).hexdigest() != params["sha"]:
                return 422, "bad sha"
            self.files.append((params["name"], data))
            return 200, "ok"
        return 404, "not found"


class FakeBoard:  # то, что admin.Board отдаёт из объявления
    def __init__(self, id, ip="127.0.0.1", port=1, kind="ok"):
        self.id, self.ip, self.port, self.kind = id, ip, port, kind

    def status(self):
        return self.kind, ""


class FakeStream:
    port = 8765

    def __init__(self):
        self.vs, self.sets = [], []
        self.st = {"fixed": None, "sound": True, "cursor": True, "paused": False, "level": 1, "viewers": 0, "live": False,
                   "levels": [{"name": "высокое", "width": 1280, "fps": 25, "kbps": 3000}] * 4, "source_label": "Монитор 1",
                   "source": {}, "quality": "высокое", "address": "10.0.0.1"}

    def viewers(self):
        return self.vs

    def state(self):
        return self.st

    def set(self, b):
        self.sets.append(b)
        if "quality" in b:
            self.st["fixed"] = None if b["quality"] == "auto" else b["quality"]
        for k in ("sound", "cursor", "paused"):
            if k in b:
                self.st[k] = b[k]


class Base(unittest.TestCase):
    def setUp(self):
        self.h = T.new_host()
        self.key = T.paired(self.h, "dev1", "Кабинет 605")
        self.stub = StubBoard({self.h.host_id: self.key})
        self.addCleanup(self.stub.close)
        self.boards = [FakeBoard("dev1", port=self.stub.port)]
        self.stream = FakeStream()
        self.dir = tempfile.mkdtemp(dir=ROOT)
        self.c = Caster(self.h, lambda: self.boards, self.stream, self.dir)


class Signing(unittest.TestCase):
    def test_vector_and_canon(self):
        K, hid, n = T.V["K"], T.V["host_id"], 1700000000000000
        p = host.sign_out(K, hid, "/h/cast", {"p": 8765}, n, "10.0.0.7:8790")
        self.assertEqual(host.canon("/h/cast", p), f"/h/cast\na=10.0.0.7:8790&h={hid}&n={n}&p=8765")  # h вместо d, a в подписи
        want = hmac.new(K.encode(), f"/h/cast\na=10.0.0.7:8790&h={hid}&n={n}&p=8765".encode(), hashlib.sha256).hexdigest()
        self.assertEqual(p["s"], want)
        # та же функция подписи, что даёт вектор протокола для /stream
        self.assertEqual(host.sign(K, T.V["req_path"], T.V["req_params"]), T.V["req_sig"])

    def test_unicode_name_roundtrip(self):
        k = "ab" * 32
        p = host.sign_out(k, "h" * 16, "/h/files/put", {"name": "Урок 5 & тест+1.pdf", "size": 3, "sha": "0" * 64}, 5, "10.0.0.7:8790")
        back = dict(parse_qsl(host._query(p), keep_blank_values=True))  # так читает доска: percent-decode, «+» остаётся в %2B
        self.assertEqual(back, p)

    def test_n_grows(self):
        h = T.new_host()
        T.paired(h, "dev1")
        ns = [int(h.outbound("dev1", "/h/stop", "10.0.0.7:8790")["n"]) for _ in range(500)]
        self.assertEqual(ns, sorted(set(ns)))
        with self.assertRaises(KeyError):
            h.outbound("nope", "/h/stop", "10.0.0.7:8790")


class Mutual(Base):
    """§2а: Host проверяет доску (hello) до cast и до тела файла; подмена адреса не получает ни команд, ни файлов."""
    def test_vector(self):
        self.assertEqual(host.mutual(T.V["K"], "board", T.V["resp_c"], T.V["resp_a"]), T.V["resp_board_x"])
        self.assertEqual(host.mutual(T.V["K"], "host", T.V["resp_c"], T.V["resp_a"]), T.V["resp_host_x"])

    def test_hello_before_cast(self):
        (r,) = self.c.start(["dev1"])
        self.assertTrue(r["ok"], r)
        (h,), (path, params) = self.stub.hellos, self.stub.calls[0]
        self.assertEqual((path, params["a"], len(h["c"])), ("/h/cast", f"127.0.0.1:{self.stub.port}", 32))
        self.assertEqual(h["a"], params["a"])

    def test_impostor_gets_nothing(self):
        logs = []
        self.h.log_cb = lambda k, t: logs.append((k, t))
        self.stub.impostor = True
        (r,) = self.c.start(["dev1"], control=True)
        self.assertFalse(r["ok"])
        self.assertIn("не подтвердила подлинность", r["error"])
        self.assertEqual(self.stub.calls, [])  # ни /h/cast
        self.assertNotIn("control", self.h.devs["dev1"]["perms"])  # право управления не выдано
        self.assertTrue([k for k, _ in logs if k == "security"])
        self.assertNotIn(self.key, json.dumps(logs))

    def tmpfile(self):
        p = os.path.join(self.dir, "f.txt")
        open(p, "wb").write(b"hello")
        return p

    def send_one(self):
        s = Share(self.h, lambda: self.boards, self.stream, self.dir, chooser=lambda: [self.tmpfile()])
        (f,) = s.pick()
        s.send([f["token"]], ["dev1"])
        for _ in range(200):
            if not s.jobs:
                break
            time.sleep(0.05)
        return s

    def test_impostor_file_body_not_sent(self):
        self.stub.impostor = True
        s = self.send_one()
        self.assertEqual((self.stub.files, self.stub.calls), ([], []))
        self.assertIn("не подтвердила подлинность", s.hist[-1]["error"])

    def test_one_hello_per_file_transfer(self):
        self.send_one()
        self.assertEqual((len(self.stub.hellos), [p for p, _ in self.stub.calls]), (1, ["/h/files/put"]))


class CastTests(Base):
    def test_start_ok_and_repeat(self):
        for _ in range(3):  # номера растут: повтор не отвергается как replay
            (r,) = self.c.start(["dev1"])
            self.assertTrue(r["ok"], r)
        path, params = self.stub.calls[0]
        self.assertEqual((path, params["p"], params["h"]), ("/h/cast", "8765", self.h.host_id))
        self.assertNotIn("d", params)
        self.assertIn("dev1", self.c.sess)

    def test_start_errors(self):
        self.assertRaises(ValueError, self.c.start, [])
        self.assertEqual(self.c.start(["zzz"])[0]["ok"], False)
        self.boards[0].kind = "off"
        self.assertIn("Нет в сети", self.c.start(["dev1"])[0]["error"])
        self.boards.clear()
        self.assertIn("Нет в сети", self.c.start(["dev1"])[0]["error"])
        self.boards.append(FakeBoard("dev1", port=self.stub.port))
        self.h.set_perms("dev1", ["audio"])
        self.assertIn("Просмотр", self.c.start(["dev1"])[0]["error"])
        self.h.set_perms("dev1", list(host.DEFAULT_PERMS))
        self.h.block("dev1")
        self.assertIn("Заблокирована", self.c.start(["dev1"])[0]["error"])
        self.h.block("dev1", False)
        self.assertEqual(self.stub.calls, [])  # недоступным доскам запрос не уходил

    def test_board_rejects(self):
        self.stub.keys[self.h.host_id] = "00" * 32  # доска забыла этот ПК / другой ключ
        r = self.c.start(["dev1"])[0]
        self.assertFalse(r["ok"])
        self.assertIn("не признала", r["error"])
        self.assertNotIn("dev1", self.c.sess)
        self.stub.keys[self.h.host_id] = self.key
        self.stub.force = (500, "boom")
        self.assertIn("boom", self.c.start(["dev1"])[0]["error"])

    def test_board_unreachable(self):
        self.boards[0].port = 1  # никто не слушает
        r = self.c.start(["dev1"])[0]
        self.assertFalse(r["ok"])
        self.assertTrue(r["error"].startswith("Доска"), r)

    def test_rows(self):
        (r,) = self.c.rows()
        self.assertTrue(r["selectable"] and r["online"] and not r["viewing"])
        self.assertNotIn("key", r)
        self.assertNotIn(self.key, json.dumps(self.c.state()))  # ключ не попадает в данные окна
        self.stream.vs = [{"dev_id": "dev1", "since": time.time() - 65, "kbps": 900, "links": 1}]
        self.assertTrue(self.c.rows()[0]["viewing"])
        a = self.c.active()
        self.assertEqual((a[0]["state"], a[0]["kbps"], a[0]["via"]), ("live", 900, "board"))

    def test_connecting_then_timeout(self):
        self.c.start(["dev1"])
        self.assertEqual(self.c.active()[0]["state"], "connecting")
        self.c.sess["dev1"]["t"] -= cast.CONNECT_WAIT + 1
        self.c.tick()
        self.assertEqual(self.c.active(), [])
        self.assertIn("не подключилась", self.c.results["dev1"]["error"])

    def test_session_follows_connection(self):
        self.c.start(["dev1"])
        self.stream.vs = [{"dev_id": "dev1", "since": time.time(), "kbps": 1, "links": 1}]
        self.c.tick()
        self.assertTrue(self.c.sess["dev1"]["live"])
        self.stream.vs = []  # смена качества: доска на миг пропала и вернулась - сеанс жив
        self.c.tick()
        self.assertIn("dev1", self.c.sess)
        self.c.sess["dev1"]["gone"] -= cast.GONE_AFTER + 1
        self.c.tick()
        self.assertNotIn("dev1", self.c.sess)

    def test_control_is_temporary(self):
        self.assertNotIn("control", self.h.devices()[0]["perms"])
        self.assertTrue(self.c.start(["dev1"], control=True)[0]["ok"])
        self.assertIn("control", self.h.devices()[0]["perms"])
        self.c.sess["dev1"]["t"] -= 100
        self.c.tick()  # доска так и не подключилась: право снято
        self.assertNotIn("control", self.h.devices()[0]["perms"])
        # право, включённое администратором вручную, не снимается
        self.h.set_perms("dev1", list(host.DEFAULT_PERMS) + ["control"])
        self.c.start(["dev1"], control=True)
        self.c.stop("dev1")
        self.assertIn("control", self.h.devices()[0]["perms"])

    def test_control_failed_cast_revokes(self):
        self.stub.force = (500, "x")
        self.assertFalse(self.c.start(["dev1"], control=True)[0]["ok"])
        self.assertNotIn("control", self.h.devices()[0]["perms"])

    def test_control_toggle_live(self):
        self.stream.vs = [{"dev_id": "dev1", "since": time.time(), "kbps": 1, "links": 1}]
        self.c.set_prefs({"control": True})
        self.assertIn("control", self.h.devices()[0]["perms"])
        self.assertTrue(self.c.active()[0]["temp_control"])
        self.c.set_prefs({"control": False})
        self.assertNotIn("control", self.h.devices()[0]["perms"])

    def test_stop_one_and_all(self):
        closed = []
        self.h.register("dev1", "view", lambda: closed.append(1))
        self.c.start(["dev1"])
        (r,) = self.c.stop("dev1")
        self.assertTrue(r["ok"], r)
        self.assertEqual(self.stub.calls[-1][0], "/h/stop")
        self.assertEqual(closed, [1])  # соединение закрыто
        self.assertEqual(self.c.sess, {})
        self.c.start(["dev1"])
        self.assertEqual([x["dev_id"] for x in self.c.stop()], ["dev1"])
        self.assertEqual(self.stream.sets[-1], {"paused": False})
        self.boards.clear()  # доска пропала из сети: соединение всё равно закрывается, причина понятна
        closed.clear()
        self.h.register("dev1", "view", lambda: closed.append(1))
        r = self.c.stop("dev1")[0]
        self.assertFalse(r["ok"])
        self.assertEqual(closed, [1])

    def test_prefs_remember(self):
        self.c.set_prefs({"dev_ids": ["dev1"], "quality": 2, "sound": False, "cursor": False})
        self.assertEqual(self.stream.sets[-1], {"quality": 2, "sound": False, "cursor": False})
        self.assertEqual(json.load(open(self.c.file, encoding="utf-8")), {"remember": False})  # без «Запоминать» ничего не сохраняется
        self.c.set_prefs({"remember": True})
        saved = json.load(open(self.c.file, encoding="utf-8"))
        self.assertEqual((saved["dev_ids"], saved["quality"], saved["sound"], saved["cursor"]), (["dev1"], 2, False, False))
        s2 = FakeStream()
        c2 = Caster(self.h, lambda: self.boards, s2, self.dir)
        self.assertEqual(c2.prefs()["dev_ids"], ["dev1"])
        c2.boot()
        self.assertEqual(s2.sets, [{"quality": 2, "sound": False, "cursor": False}])
        self.assertRaises(ValueError, c2.set_prefs, {"dev_ids": "x"})


class ShareTests(Base):
    def setUp(self):
        super().setUp()
        self.f = os.path.join(self.dir, "Урок №5.txt")
        self.data = os.urandom(300_000)
        open(self.f, "wb").write(self.data)
        self.s = Share(self.h, lambda: self.boards, self.stream, self.dir, chooser=lambda: [self.f, os.path.join(self.dir, "нет.txt")])

    def wait(self, jobs=0, t=10):
        end = time.time() + t
        while time.time() < end and len(self.s.jobs) > jobs:
            time.sleep(0.02)
        self.assertLessEqual(len(self.s.jobs), jobs)

    def test_send_ok(self):
        (f,) = self.s.pick()  # несуществующий файл отброшен
        self.assertEqual(set(f), {"token", "name", "size"})  # путь окну не отдаётся
        r = self.s.send([f["token"]], ["dev1"])
        self.assertEqual((r["queued"], r["skipped"]), (1, []))
        self.wait()
        self.assertEqual(self.stub.files, [("Урок №5.txt", self.data)])
        (h,) = self.s.state()["history"]
        self.assertEqual((h["status"], h["dir"], h["board"], h["size"]), ("done", "out", "Кабинет 605", 300_000))
        self.assertEqual(self.s.picked, {})
        self.assertEqual(json.load(open(self.s.file, encoding="utf-8"))[0]["name"], "Урок №5.txt")  # история пережила бы перезапуск

    def test_two_boards_queue(self):
        self.h.open_pairing()
        key2 = T.board_pair(self.h, "dev2", "Кабинет 7")[0]
        self.stub.keys[self.h.host_id] = self.key  # один заглушечный агент отвечает за обе: ключи у Host разные
        self.boards.append(FakeBoard("dev2", port=self.stub.port))
        (f,) = self.s.pick()
        self.assertEqual(self.s.send([f["token"]], ["dev1", "dev2"])["queued"], 2)
        self.wait()
        # dev2 подписан своим ключом: заглушка с ключом dev1 его отвергает, и это видно в истории как понятная ошибка
        st = sorted(x["status"] for x in self.s.state()["history"])
        self.assertEqual(st, ["done", "error"])
        self.assertIn("не признала", [x for x in self.s.state()["history"] if x["status"] == "error"][0]["error"])
        self.assertNotEqual(key2, self.key)

    def test_rules(self):
        self.assertRaises(ValueError, self.s.send, ["nope"], ["dev1"])  # токен не из диалога - путь не принимается
        (f,) = self.s.pick()
        self.assertRaises(ValueError, self.s.send, [f["token"]], [])
        self.h.set_perms("dev1", ["view"])
        r = self.s.send([f["token"]], ["dev1", "zzz"])
        self.assertEqual(r["queued"], 0)
        self.assertEqual(len(r["skipped"]), 2)
        self.assertIn("Получение файлов", r["skipped"][0]["error"])
        self.assertEqual(self.stub.calls, [])

    def test_offline_and_errors(self):
        (f,) = self.s.pick()
        self.boards[0].kind = "off"
        self.s.send([f["token"]], ["dev1"])
        self.wait()
        self.assertEqual(self.s.state()["history"][0]["error"], "Доска не в сети.")
        self.boards[0].kind = "ok"
        (f,) = self.s.pick()
        self.stub.force = (507, "no space")
        self.s.send([f["token"]], ["dev1"])
        self.wait()
        h = self.s.state()["history"][0]
        self.assertEqual(h["status"], "error")
        self.assertIn("не хватает места", h["error"])
        self.assertEqual(self.stub.files, [])

    def test_abrupt_close(self):
        (f,) = self.s.pick()
        self.stub.force = (0, "")
        self.s.send([f["token"]], ["dev1"])
        self.wait()
        h = self.s.state()["history"][0]
        self.assertEqual(h["status"], "error")
        self.assertTrue(h["error"].startswith("Доска"), h)

    def test_cancel(self):
        old = cast.SHARE_RATE
        cast.SHARE_RATE = 60_000  # медленно, пока «кто-то смотрит»
        self.addCleanup(setattr, cast, "SHARE_RATE", old)
        self.stream.vs = [{"dev_id": "dev1", "since": 0, "kbps": 0, "links": 1}]
        (f,) = self.s.pick()
        self.s.send([f["token"]], ["dev1"])
        for _ in range(300):
            if self.s.jobs and self.s.jobs[0]["status"] == "sending" and self.s.jobs[0]["done"]:
                break
            time.sleep(0.02)
        self.assertTrue(self.s.state()["limited"])
        self.s.cancel(self.s.jobs[0]["id"])
        self.wait()
        self.assertEqual(self.s.state()["history"][0]["status"], "cancelled")
        self.assertEqual(self.stub.files, [])

    def test_rate_limit_only_with_viewers(self):
        cast.SHARE_RATE, old = 200_000, cast.SHARE_RATE
        self.addCleanup(setattr, cast, "SHARE_RATE", old)
        self.stream.vs = [{"dev_id": "dev1", "since": 0, "kbps": 0, "links": 1}]
        (f,) = self.s.pick()
        t0 = time.time()
        self.s.send([f["token"]], ["dev1"])
        self.wait()
        self.assertGreater(time.time() - t0, 1.0)  # 300 КБ при 200 КБ/с
        self.assertEqual(len(self.stub.files), 1)

    def test_incoming_history(self):
        self.h.files_cb = self.s.record_in
        sha = hashlib.sha256(b"abc").hexdigest()
        import io
        self.h.put_file({"dev_id": "dev1", "name": "Кабинет 605"}, io.BytesIO(b"abc"), {"name": "a.txt", "size": "3", "sha": sha})
        (h,) = self.s.state()["history"]
        self.assertEqual((h["dir"], h["name"], h["board"]), ("in", "a.txt", "Кабинет 605"))


class ServerSide(unittest.TestCase):
    """Пауза, качество и звук в server.py: без ffmpeg, с настоящими Viewer и HTTP-обработчиком."""
    @classmethod
    def setUpClass(cls):
        import server
        cls.srv = server
        server.start_encoder = server.stop_encoder = lambda: None
        cls.h = server.HOST = host.Host(dir=tempfile.mkdtemp(dir=ROOT), name=lambda: "ПК")
        cls.httpd = ThreadingHTTPServer(("127.0.0.1", 0), server.H)
        cls.httpd.daemon_threads = True
        cls.port = cls.httpd.server_address[1]
        threading.Thread(target=cls.httpd.serve_forever, daemon=True).start()
        cls.key = T.paired(cls.h, "dev1", "Каб 1")
        cls.st = server.Stream(cls.port)

    @classmethod
    def tearDownClass(cls):
        cls.httpd.shutdown()

    def open_stream(self):
        p = T.req("dev1", self.key, "/stream", {"a": f"127.0.0.1:{self.port}"})
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=6)
        c.request("GET", "/stream?" + urlencode(p, quote_via=quote))
        r = c.getresponse()
        for _ in range(200):
            if self.srv.clients:
                break
            time.sleep(0.01)
        (v,) = list(self.srv.clients)
        v.skip = False
        return c, r, v

    def test_quality_validation_and_fixed(self):
        srv = self.srv
        for bad in (9, -1, "high", True, 1.5):
            self.assertRaises(ValueError, self.st.set, {"quality": bad})
        self.st.set({"quality": 3})
        self.assertEqual((srv.fixed, srv.level), (3, 3))
        self.assertEqual(self.st.state()["fixed"], 3)
        self.st.set({"quality": "auto"})
        self.assertIsNone(srv.fixed)
        srv.level = 0

    def test_sound_cursor_flags(self):
        import capsource
        self.st.set({"sound": False, "cursor": False})
        self.assertFalse(self.srv.sound)
        self.assertFalse(self.srv.source["cursor"])
        self.assertIn("draw_mouse=0", " ".join(capsource.grab_args(self.srv.source, [{"x": 0, "y": 0, "w": 10, "h": 10, "primary": True}], "ddagrab", 25)))
        self.st.set({"sound": True, "cursor": True})
        self.assertIn("draw_mouse=1", " ".join(capsource.grab_args(self.srv.source, [{"x": 0, "y": 0, "w": 10, "h": 10, "primary": True}], "ddagrab", 25)))
        # источник из старого окна (без cursor) выбор курсора не сбрасывает
        self.st.set({"cursor": False})
        self.st.set({"source": {"mode": "monitor", "monitor": 0}})
        self.assertFalse(self.srv.source["cursor"])
        self.st.set({"cursor": True})

    def test_pause_sends_nothing_and_resumes(self):
        srv = self.srv
        c, r, v = self.open_stream()
        video = b"\x47\x01\x00\x10" + b"\x00" * 184
        self.assertEqual([x["dev_id"] for x in self.st.viewers()], ["dev1"])
        self.st.set({"paused": True})
        # pump при паузе кадры выбрасывает: имитируем его вход
        class P:
            stdout = type("S", (), {"chunks": [video * 3], "read1": lambda s, n: s.chunks.pop(0) if s.chunks else b""})()
        srv.pump(P)
        self.assertEqual(v.size, 0)  # ничего не легло в очередь зрителя
        got = r.read(188)  # зато соединение живо: пустой TS-пакет раз в пару секунд
        self.assertEqual(got, srv.NULL_TS)
        self.st.set({"paused": False})
        self.assertTrue(v.skip)  # после паузы - с ключевого кадра
        v.skip = False
        srv.push(v, video)
        self.assertEqual(r.read(188), video)
        c.close()
        for _ in range(200):
            if not srv.clients:
                break
            time.sleep(0.01)
        self.assertFalse(srv.paused)

    def test_pause_reset_when_everyone_left(self):
        c, r, v = self.open_stream()
        self.st.set({"paused": True})
        c.close()
        self.h.kick("dev1")
        for _ in range(300):
            if not self.srv.clients:
                break
            time.sleep(0.01)
        time.sleep(0.1)
        self.assertFalse(self.srv.paused)

    def test_viewers_bitrate(self):
        c, r, v = self.open_stream()
        v.rate = (time.time() - 2, 0, 0)
        v.sent = 250_000  # 2 с назад было 0: 1 Мбит/с
        (o,) = self.st.viewers()
        self.assertTrue(900 <= o["kbps"] <= 1100, o)
        c.close()


if __name__ == "__main__":
    try:
        unittest.main(verbosity=1, exit=False)
    finally:
        shutil.rmtree(ROOT, ignore_errors=True)
