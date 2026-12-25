"""python pc/test_e2e.py - независимая сквозная проверка Host (настоящий server.H) и сценариев безопасности.

Класс KotlinE2E: клиентом выступает СКОМПИЛИРОВАННЫЙ Kotlin (Sign.kt, HostCrypto.kt, ShareLogic.kt настоящие; шаги
HostLink.pair/signed/request/filesUrl повторены в app/android/app/src/test/kotlin/.../HostE2EClient.kt, т.к. сам HostLink
требует Android). Нужны kotlinc (Android Studio или KOTLINC=путь) и java; нет - класс пропускается. E2E_JAR=готовый jar ускоряет.
Класс Security: «плата» на Python со своей подписью (host.py для подписи не используется), сырые сокеты.
Данные - во временных APPDATA/USERPROFILE; SendInput и ffmpeg не вызываются (Controller получает фиктивный sender)."""
import hashlib, hmac, http.client, http.server, json, os, queue, re, secrets, shutil, socket, subprocess, sys, tempfile, threading, time, types, unittest
from urllib.parse import quote, urlencode

ROOT = tempfile.mkdtemp(prefix="cse2e")
os.environ["APPDATA"] = os.path.join(ROOT, "appdata")
os.environ["USERPROFILE"] = os.path.join(ROOT, "profile")
HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import host  # noqa: E402
import inputctl  # noqa: E402
import server  # noqa: E402

PRIME = int(open(os.path.join(REPO, "docs", "dh-prime.hex")).read().strip(), 16)
HOST = server.HOST
SENT = []  # записи, которые Controller "отправил в SendInput"
ENC = {"start": 0}


class FakeCtl(inputctl.Controller):
    def __init__(self):
        super().__init__(sender=lambda recs: (SENT.append(list(recs)), len(recs))[1], vscreen=lambda: (0, 0, 1920, 1080))


def mouse_flags():
    return [r.mi.dwFlags for batch in SENT for r in batch if r.type == 0]


def key_recs():
    return [(r.ki.wVk, r.ki.dwFlags) for batch in SENT for r in batch if r.type == 1]


# ---------- независимая подпись и HTTP ----------

def sig(key, path, params):
    canon = path + "\n" + "&".join(f"{k}={params[k]}" for k in sorted(params) if k != "s")
    return hmac.new(key.encode(), canon.encode("utf-8"), hashlib.sha256).hexdigest()


def mac(k, m):
    return hmac.new(k, m.encode("utf-8"), hashlib.sha256).digest()


PORT = None
ADDR = None
_n = [time.time_ns() // 1000]


def nxt():
    _n[0] += 1
    return _n[0]


def http_call(method, target, body=None, headers=None, timeout=10, src=None):
    c = http.client.HTTPConnection("127.0.0.1", PORT, timeout=timeout, source_address=(src, 0) if src else None)
    try:
        c.request(method, target, body=body, headers=headers or {})
        r = c.getresponse()
        return r.status, r.read()
    finally:
        c.close()


def raw(data, timeout=5, read=300):
    s = socket.create_connection(("127.0.0.1", PORT), timeout=timeout)
    try:
        s.sendall(data)
        try:
            return s.recv(read)
        except (socket.timeout, ConnectionError):
            return b""
    finally:
        s.close()


def status_of(resp):
    return int(resp.split(b" ", 2)[1]) if resp.startswith(b"HTTP/") else None


def wait(cond, t=3.0):
    end = time.time() + t
    while time.time() < end:
        if cond():
            return True
        time.sleep(0.01)
    return bool(cond())


def reset_limits():
    HOST.banned.clear(), HOST.fails.clear(), HOST.begins.clear()


def pair_http(dev, name, code=None, decide=True, model="m", before=None, src=None):
    """Сопряжение по HTTP независимой реализацией. decide: True - привязать, False - отклонить, None - не решать (вернуть поток)."""
    x = 2 + secrets.randbelow(1 << 255)
    A = format(pow(2, x, PRIME), "x")
    st, b = http_call("POST", "/pair/begin", json.dumps({"dev_id": dev, "name": name, "model": model, "app": "1", "A": A}).encode(), src=src)
    if st != 200:
        return {"st": st, "body": b}
    b = json.loads(b)
    S = pow(int(b["B"], 16), x, PRIME).to_bytes(256, "big")
    T = f"caspian-pair-v1|{b['pair_id']}|{b['nh']}|{A}|{b['B']}"
    mk = mac(S, f"mk|{code or HOST.win['code']}|{T}")
    body = json.dumps({"pair_id": b["pair_id"], "proof": mac(mk, "board|" + T).hex()}).encode()
    res = {}
    if before:
        before()
    th = threading.Thread(target=lambda: res.update(r=http_call("POST", "/pair/finish", body, timeout=20, src=src)))
    th.start()
    out = {"begin": b, "sas": f"{int.from_bytes(mac(mk, 'sas|' + T)[:4], 'big') % 10000:04d}", "th": th, "res": res, "mk": mk, "T": T}
    if decide is None:
        return out
    wait(lambda: HOST.pairing_state()["pending"] or not th.is_alive())
    p = HOST.pairing_state()["pending"]
    if p:
        (HOST.approve if decide else HOST.deny)(p["pair_id"])
    th.join(10)
    out["st"], out["body"] = res["r"]
    if out["st"] == 200:
        r = json.loads(out["body"])
        if r.get("status") == "ok":
            assert hmac.compare_digest(r["tag"], mac(mk, f"host|{r['ct']}|{T}|{HOST.host_id}").hex())
            out["key"] = bytes(a ^ c for a, c in zip(bytes.fromhex(r["ct"]), mac(mk, "wrap|" + T))).hex()
    return out


class Board:
    def __init__(self, dev, name=None, perms=None):
        name = name or f"Плата {dev}-{secrets.token_hex(3)}"  # своя папка Received у каждой платы: тесты не мешают друг другу
        HOST.open_pairing()
        r = pair_http(dev, name)
        self.dev, self.name, self.key = dev, name, r["key"]
        if perms is not None:
            HOST.set_perms(dev, perms)

    def url(self, path, extra=None, a=True, n=None, key=None, dev=None, auto_c=True):
        p = {"d": dev or self.dev, "n": str(n or nxt())} | (extra or {})
        if path == "/host/info" and auto_c and "c" not in p:
            p["c"] = secrets.token_hex(16)  # §2а: Host требует вызов c
        if a is True:
            p["a"] = ADDR
        elif a:
            p["a"] = a
        p["s"] = sig(key or self.key, path, p)
        return path + "?" + urlencode(p, quote_via=quote)

    def call(self, method, path, extra=None, body=None, bh=True, timeout=10, **kw):
        extra = dict(extra or {})
        if body is not None and bh:
            extra["bh"] = hashlib.sha256(body).hexdigest()
        return http_call(method, self.url(path, extra, **kw), body, timeout=timeout)

    def stream(self):
        c = http.client.HTTPConnection("127.0.0.1", PORT, timeout=5)
        c.request("GET", self.url("/stream"))
        return c, c.getresponse()

    def put(self, name, data, sha=None, size=None):
        q = {"name": name, "size": str(len(data) if size is None else size), "sha": hashlib.sha256(data).hexdigest() if sha is None else sha}
        return self.call("POST", "/files/put", q, data, bh=False)

    def received(self):
        return os.path.join(os.environ["USERPROFILE"], "CaspianShare", "Received", host.clean_name(self.name))


def pkt(pid):
    return (bytes([0x47, pid >> 8, pid & 255, 0x10])).ljust(188, b"\xff")


def stream_viewer(dev):
    wait(lambda: any(v.dev == dev for v in server.clients))
    (v,) = [v for v in server.clients if v.dev == dev]
    v.skip = False
    return v


def setUpModule():
    global PORT, ADDR
    server.inputctl = types.SimpleNamespace(Controller=FakeCtl)
    server.start_encoder = lambda: ENC.__setitem__("start", ENC["start"] + 1)
    server.stop_encoder = lambda: None
    server.httpd = server.Srv(("127.0.0.1", 0), server.H)
    PORT = server.httpd.server_address[1]
    ADDR = f"127.0.0.1:{PORT}"
    threading.Thread(target=server.httpd.serve_forever, daemon=True).start()


def tearDownModule():
    server.httpd.shutdown()
    shutil.rmtree(ROOT, ignore_errors=True)


class Base(unittest.TestCase):
    def setUp(self):
        reset_limits()
        SENT.clear()
        server.ctl_dev = None
        HOST.stop_control()
        for d in [d["dev_id"] for d in HOST.devices()]:
            HOST.remove(d)
        p = HOST.pairing_state()["pending"]
        if p:
            HOST.deny(p["pair_id"])
        HOST.close_pairing()
        wait(lambda: not server.clients)


# =====================================================================
# Kotlin <-> Python
# =====================================================================

def find_kotlinc():
    for c in (os.environ.get("KOTLINC"), shutil.which("kotlinc.bat"), shutil.which("kotlinc"),
              r"C:\Program Files\Android\Android Studio\plugins\Kotlin\kotlinc\bin\kotlinc.bat"):
        if c and os.path.exists(c):
            return c
    return None


class KClient:
    def __init__(self, jar):
        self.p = subprocess.Popen(["java", "-Dfile.encoding=UTF-8", "-jar", jar], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=open(os.path.join(ROOT, "kotlin-stderr.txt"), "ab"))
        self.q, self.sq = queue.Queue(), queue.Queue()
        threading.Thread(target=self._pump, daemon=True).start()

    def _pump(self):
        for line in self.p.stdout:
            f = line.decode("utf-8").rstrip("\r\n").split("\t")
            (self.sq if f[0] == "STREAM" else self.q).put(f)

    def send(self, *f):
        self.p.stdin.write(("\t".join(str(x) for x in f) + "\n").encode("utf-8"))
        self.p.stdin.flush()

    def read(self, tag, timeout=30):
        while True:
            f = self.q.get(timeout=timeout)
            if f[0] == tag:
                return f[1:]
            if f[0] == "ERR":
                raise AssertionError(f)

    def res(self, *f, timeout=30):
        self.send(*f)
        st, *body = self.read("RES", timeout)
        return int(st), "\t".join(body)


class FakeHost:
    """«ПК», подсунутый по UDP-объявлению: либо отвечает сам неверным x, либо ретранслирует запросы настоящему Host (rewrite_a - ещё и
    подменяет a на адрес настоящего Host). seen - всё, что до него дошло."""

    def __init__(self, relay=False, rewrite_a=False):
        self.seen = []
        outer = self

        class Hd(http.server.BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def handle_any(self):
                outer.seen.append(self.path)
                n = int(self.headers.get("Content-Length") or 0)
                body = self.rfile.read(n) if n else None
                if relay:
                    path = self.path
                    if rewrite_a:
                        path = re.sub(r"(?<=[?&])a=[^&]*", "a=" + quote(ADDR, safe=""), path)
                    st, data = http_call(self.command, path, body)
                else:
                    st, data = 200, json.dumps({"proto": 1, "perms": ["view", "control", "files_put"], "x": "0" * 64}).encode()
                self.send_response(st)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            do_GET = do_POST = handle_any

        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Hd)
        self.addr = f"127.0.0.1:{self.srv.server_address[1]}"
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def close(self):
        self.srv.shutdown()
        self.srv.server_close()


class KotlinE2E(Base):
    jar = None
    k = None

    @classmethod
    def setUpClass(cls):
        cls.jar = os.environ.get("E2E_JAR")
        if not cls.jar:
            kc = find_kotlinc()
            if not kc or not shutil.which("java"):
                raise unittest.SkipTest("нет kotlinc/java: Kotlin-часть не запущена")
            cls.jar = os.path.join(ROOT, "e2e.jar")
            m = os.path.join(REPO, "app", "android", "app", "src")
            srcs = [os.path.join(m, "main", "kotlin", "com", "example", "board_viewer", f) for f in ("Sign.kt", "HostCrypto.kt")]
            srcs += [os.path.join(m, "test", "kotlin", "com", "example", "board_viewer", f) for f in ("ShareLogic.kt", "HostE2EClient.kt")]
            r = subprocess.run([kc, *srcs, "-include-runtime", "-d", cls.jar], capture_output=True, timeout=600)
            if r.returncode or not os.path.exists(cls.jar):
                raise RuntimeError("kotlinc не собрал клиента: " + r.stdout.decode("cp866", "replace")[-800:] + r.stderr.decode("cp866", "replace")[-800:])
        cls.k = KClient(cls.jar)
        cls.dev = "kt0123456789abcd"

    @classmethod
    def tearDownClass(cls):
        if cls.k:
            try:
                cls.k.send("quit")
                cls.k.p.wait(10)
            except Exception:
                cls.k.p.kill()

    def setUp(self):  # Base.setUp стёрла бы привязку Kotlin-клиента: тут только лимиты и заглушка управления
        reset_limits()
        SENT.clear()
        HOST.close_pairing()

    def kinfo(self):
        """Kotlin: GET /host/info?c=... -> (код, x сошёлся, тело)."""
        self.k.send("info")
        st, ok, *body = self.k.read("INFO")
        return int(st), ok == "true", "\t".join(body)

    def kpair(self, decide=True):
        """Kotlin проходит сопряжение; decide: True - привязать, False - отклонить. -> (sas Kotlin, [PAIR ...])."""
        HOST.open_pairing()
        self.k.send("pair", ADDR, HOST.win["code"])
        sas = self.k.read("SAS")[0]
        ok = wait(lambda: HOST.pairing_state()["pending"] is not None, 5)
        if not ok:
            return sas, self.k.read("PAIR")
        p = HOST.pairing_state()["pending"]
        self.assertEqual(p["sas"], sas, "SAS Kotlin и Host должны совпасть")
        self.assertEqual((p["name"], p["model"]), ("Kotlin E2E", "JVM"))
        (HOST.approve if decide else HOST.deny)(p["pair_id"])
        return sas, self.k.read("PAIR")

    def test_01_pairing(self):
        HOST.open_pairing()
        wrong = "000000" if HOST.win["code"] != "000000" else "111111"
        self.k.send("pair", ADDR, wrong)
        self.k.read("SAS")
        self.assertEqual(self.k.read("PAIR"), ["fail", "bad_code"])
        self.assertEqual(HOST.win["bad"], 1)
        sas, r = self.kpair(decide=True)
        self.assertEqual(r[0], "ok", r)
        self.assertRegex(sas, r"^\d{4}$")
        _, hid, key, perms = r[:4]
        self.assertEqual(hid, HOST.host_id)
        self.assertEqual(key, HOST.devs[self.dev]["key"])  # Kotlin расшифровал именно K, выданный Host
        self.assertEqual([p.strip() for p in perms.split(",")], list(host.DEFAULT_PERMS))
        # код одноразовый: второй заход Kotlin тем же окном не проходит
        HOST.win = {"code": "424242", "expires": time.time() + 100, "bad": 0, "used": True, "temp_hours": None, "begins": 0}
        self.k.send("pair", ADDR, "424242")
        self.assertEqual(self.k.read("PAIR"), ["fail", "off"])
        HOST.close_pairing()

    def test_02_deny_keeps_old_key(self):
        old = HOST.devs[self.dev]["key"]
        sas, r = self.kpair(decide=False)
        self.assertEqual(r, ["fail", "denied"])
        self.assertEqual(HOST.devs[self.dev]["key"], old)  # отказ не трогает привязку
        self.assertEqual(self.kinfo()[:2], (200, True))

    def test_03_info_and_mutual_x(self):
        st, ok, body = self.kinfo()
        info = json.loads(body)
        self.assertEqual((st, ok, info["proto"], info["host_id"]), (200, True, 1, HOST.host_id))  # ok: Kotlin сверил x с K
        self.assertEqual(info["perms"], list(host.DEFAULT_PERMS))
        self.assertIn("files_put", info["features"])
        self.assertRegex(info["x"], r"^[0-9a-f]{64}$")
        self.assertNotIn(HOST.devs[self.dev]["key"], body)

    def test_04_stream_header_bytes_and_kick(self):
        self.assertEqual(http_call("GET", "/stream")[0], 403)  # без подписи
        start = ENC["start"]
        st, ctype = self.k.res("stream")
        self.assertEqual((st, ctype), (200, "video/MP2T"))
        v = stream_viewer(self.dev)
        self.assertGreater(ENC["start"], start)
        server.push(v, pkt(0x100) * 5)
        self.assertTrue(wait(lambda: self._bytes() >= 188 * 5), self._bytes())
        HOST.kick(self.dev)
        self.assertEqual(self.k.sq.get(timeout=3)[:2], ["STREAM", "closed"])

    def _bytes(self):
        return int(self.k.res("streamstat")[1].split("=")[1])

    def test_05_replay_and_bad_key(self):
        self.k.res("req", "POST", "/ctl/close", '{"session":"zz"}')  # любой подписанный запрос (403 no permission: control)
        self.assertEqual(self.k.res("resend"), (403, "bad sig"))  # тот же запрос байт-в-байт - повтор
        st, body = self.k.res("stream")  # свежий n - можно
        self.assertEqual(st, 200)
        HOST.kick(self.dev)
        self.k.sq.get(timeout=3)
        good = HOST.devs[self.dev]["key"]
        self.k.send("setkey", "0" * 64)
        self.k.read("OK")
        self.assertEqual(self.kinfo(), (403, False, "bad sig"))
        self.k.send("setkey", good)
        self.k.read("OK")
        self.assertEqual(self.kinfo()[:2], (200, True))

    def test_06_foreign_addr(self):
        self.k.send("fakea", f"10.9.9.9:{PORT}")
        self.k.read("OK")
        try:
            self.assertEqual(self.kinfo(), (403, False, "bad addr"))
            # до подтверждения ПК ничего не уходит: verifyHost получает bad addr и запрос не отправляется
            self.assertEqual(self.k.res("stream"), (0, "bad addr"))
            self.assertEqual(self.k.res("req", "POST", "/ctl/open", '{"session":"s","mode":"direct"}'), (0, "bad addr"))
            f = os.path.join(ROOT, "a.bin")
            open(f, "wb").write(b"abc")
            self.assertEqual(self.k.res("put", "x.txt", f), (0, "bad addr"))
            self.k.send("fakea", f"127.0.0.1:{PORT + 1}")  # свой ip, чужой порт
            self.k.read("OK")
            self.assertEqual(self.kinfo(), (403, False, "bad addr"))
        finally:
            self.k.send("fakea", "-")
            self.k.read("OK")
        self.assertEqual(self.kinfo()[:2], (200, True))  # номера при bad addr не потрачены, ключ жив

    def test_07_control(self):
        body = '{"session":"ks1","mode":"direct"}'
        st, text = self.k.res("req", "POST", "/ctl/open", body)
        self.assertEqual((st, text), (403, "no permission: control"))
        self.assertEqual(ShareLogicCode(self.k, 403, text), "perm")
        HOST.set_perms(self.dev, list(host.DEFAULT_PERMS) + ["control"])
        st, text = self.k.res("req", "POST", "/ctl/open", body)
        self.assertEqual((st, json.loads(text)), (200, {"ok": True, "session": "ks1"}))
        self.assertEqual(HOST.control_state()["dev_id"], self.dev)
        ev = json.dumps({"session": "ks1", "events": [{"t": "hb"}, {"t": "down", "b": "l", "x": .5, "y": .5},
                                                         {"t": "text", "s": "Привет, мир ✓ 😀"}, {"t": "key", "vk": "A", "down": True}]},
                        ensure_ascii=False)
        st, text = self.k.res("req", "POST", "/ctl/events", ev)
        self.assertEqual((st, json.loads(text)), (200, {"ok": True, "applied": 4}))  # bh сошёлся для не-ASCII тела
        self.assertIn(inputctl.LDOWN, mouse_flags())
        units = [r.ki.wScan for b in SENT for r in b if r.type == 1 and r.ki.dwFlags == inputctl.KUNI]
        self.assertEqual(units[:2], [0x41F, 0x440])  # П, р: текст дошёл как UTF-16
        self.assertEqual(self.k.res("resend"), (403, "bad sig"))  # повтор событий
        SENT.clear()
        st, text = self.k.res("req", "POST", "/ctl/close", '{"session":"ks1"}')
        self.assertEqual(st, 200)
        self.assertIn(inputctl.LUP, mouse_flags())  # зажатая кнопка отпущена
        self.assertIn((0x41, inputctl.KUP), key_recs())  # и клавиша
        self.assertTrue(HOST.control_free())
        HOST.set_perms(self.dev, list(host.DEFAULT_PERMS))

    def test_08_files(self):
        folder = os.path.join(os.environ["USERPROFILE"], "CaspianShare", "Received", "Kotlin E2E")
        data = os.urandom(300_000)
        f = os.path.join(ROOT, "k.bin")
        open(f, "wb").write(data)
        name = "Отчёт №1 + план & ещё.txt"
        st, text = self.k.res("put", name, f)
        self.assertEqual((st, json.loads(text)), (200, {"ok": True, "name": name}))
        self.assertEqual(open(os.path.join(folder, name), "rb").read(), data)  # имя с юникодом, пробелами, + и & дошло
        st, text = self.k.res("put", name, f)
        self.assertEqual(json.loads(text)["name"], "Отчёт №1 + план & ещё (2).txt")
        st, text = self.k.res("put", "..\\..\\evil.dll", f)
        self.assertEqual((st, json.loads(text)["name"]), (200, "evil.dll"))
        self.assertTrue(os.path.isfile(os.path.join(folder, "evil.dll")))
        before = sorted(os.listdir(folder))
        fs = os.path.join(ROOT, "small.bin")  # отказ до чтения тела: большое тело поймало бы RST (см. test_16)
        open(fs, "wb").write(os.urandom(2000))
        self.assertEqual(self.k.res("put", "bad.txt", fs, "0" * 64)[0], 422)  # повреждённый sha
        self.assertEqual(self.k.res("resend")[0], 403)  # повтор того же подписанного запроса
        self.assertEqual(self.k.res("put", "bad.txt", fs, "-", "5"), (400, "size mismatch"))
        self.assertEqual(sorted(os.listdir(folder)), before)  # ни файла, ни .part
        HOST.set_perms(self.dev, ["view"])
        st, text = self.k.res("put", "n.txt", fs)
        self.assertEqual((st, text), (403, "no permission: files_put"))
        self.assertEqual(ShareLogicCode(self.k, st, text), "perm")
        HOST.set_perms(self.dev, list(host.DEFAULT_PERMS))
        self.assertEqual(sorted(os.listdir(folder)), before)

    def test_09_perms_block_and_codes(self):
        HOST.set_perms(self.dev, ["audio"])
        self.assertEqual(self.k.res("stream"), (403, "no permission: view"))
        HOST.set_perms(self.dev, list(host.DEFAULT_PERMS))
        HOST.block(self.dev, True)
        st, ok, text = self.kinfo()
        self.assertEqual((st, ok, text, ShareLogicCode(self.k, st, text)), (403, False, "blocked", "blocked"))
        HOST.block(self.dev, False)
        self.assertEqual(ShareLogicCode(self.k, 403, "expired"), "expired")
        self.assertEqual(ShareLogicCode(self.k, 403, "bad sig"), "sig")
        self.assertEqual(ShareLogicCode(self.k, 422, "bad sha"), "bad_sha")

    def test_10_unverified_host_gets_nothing(self):
        """ПК, подсунутый по UDP-объявлению, не знает K: x не сходится, и ни поток, ни события, ни файлы к нему не уходят."""
        real = ADDR
        f = os.path.join(ROOT, "u.bin")
        open(f, "wb").write(b"secret")
        body = '{"session":"s","mode":"direct"}'
        for relay, rewrite, want in ((False, False, "unverified"), (True, False, "bad addr"), (True, True, "bad sig")):
            fake = FakeHost(relay, rewrite)
            try:
                self.k.send("setaddr", fake.addr)
                self.k.read("OK")
                self.assertEqual(self.k.res("stream"), (0, want), (relay, rewrite))
                self.assertEqual(self.k.res("req", "POST", "/ctl/open", body), (0, want))
                self.assertEqual(self.k.res("put", "x.txt", f), (0, want))
                self.assertEqual(len(fake.seen), 3)
                self.assertTrue(all(p.startswith("/host/info?") for p in fake.seen), fake.seen)  # ни /stream, ни /ctl, ни /files
                self.assertNotIn("secret", " ".join(fake.seen))
            finally:
                self.k.send("setaddr", real)
                self.k.read("OK")
                fake.close()
            reset_limits()
        self.assertEqual(self.kinfo()[:2], (200, True))

    def test_11_board_agent_hello_interop(self):
        """Host -> доска: подписанные Host'ом /h/* принимает Kotlin-проверка; ответ /h/hello Kotlin принимает Host.verify_board."""
        a = "127.0.0.1:8790"
        HOST.set_perms(self.dev, list(host.DEFAULT_PERMS))

        def board(ip, port, path, signed, timeout=6):  # агент доски = Kotlin (inbound)
            return self.k.res("inbound", path, urlencode(signed, quote_via=quote), f"{ip}:{port}")
        q = urlencode(HOST.outbound(self.dev, "/h/cast", a, {"p": str(PORT)}), quote_via=quote)
        self.assertEqual(self.k.res("inbound", "/h/cast", q, a), (200, "ok"))  # подпись Host принята
        self.assertEqual(self.k.res("inbound", "/h/cast", q, a), (403, "bad sig"))  # повтор
        q = urlencode(HOST.outbound(self.dev, "/h/cast", a, {"p": str(PORT)}), quote_via=quote)
        self.assertEqual(self.k.res("inbound", "/h/cast", q, "127.0.0.1:9999"), (403, "bad addr"))  # пересланный чужой запрос
        self.assertEqual(self.k.res("inbound", "/h/cast", q, a), (200, "ok"))  # и номер при bad addr не сожжён
        # hello: Kotlin отвечает, Host проверяет x
        try:
            HOST.verify_board(self.dev, "127.0.0.1", 8790, get=board)
        except host.BoardError as e:
            self.fail(f"Host.verify_board отверг честный ответ Kotlin /h/hello: {e.text!r} "
                      f"(HostLink.inbound отдаёт JSON {{\"x\": ...}}, PROTOCOL §2а)")

    def test_12_revoke_during_stream_then_unknown_device(self):
        st, _ = self.k.res("stream")
        self.assertEqual(st, 200)
        stream_viewer(self.dev)
        t0 = time.time()
        HOST.remove(self.dev)
        self.assertEqual(self.k.sq.get(timeout=3)[:2], ["STREAM", "closed"])
        self.assertLess(time.time() - t0, 2)
        st, ok, text = self.kinfo()
        self.assertEqual((st, ok, text), (403, False, "unknown device"))  # PROTOCOL §2 называет "revoked": Host для удалённой доски шлёт unknown device
        self.assertEqual(ShareLogicCode(self.k, st, text), "revoked")  # клиент обе формулировки считает отзывом
        self.assertEqual(self.k.res("stream"), (0, "none"))  # привязка на доске удалена

    def test_13_repair_after_revoke_new_key(self):
        sas, r = self.kpair()
        self.assertEqual(r[0], "ok")
        self.assertEqual(r[2], HOST.devs[self.dev]["key"])
        self.assertEqual(self.kinfo()[:2], (200, True))

    def test_14_safename(self):
        for n in ("..\\..\\Windows/system32/evil.dll", "a<b>c:d\"e|f?g*.txt", "con.txt", " . ", "x" * 300 + ".pdf", "COM1", "a\u202eb.exe"):
            self.k.send("safename", n)
            out = self.k.read("OK")[0]
            self.assertFalse(any(c in out for c in '/\\:*?"<>|'), (n, out))
            self.assertLessEqual(len(out), 120)
            self.assertNotRegex(out.split(".")[0].lower(), r"^(con|prn|aux|nul|com\d|lpt\d)$")


def ShareLogicCode(k, st, text):
    k.send("errcode", st, text)
    return k.read("OK")[0]


# =====================================================================
# Сценарии безопасности (ТЗ §101)
# =====================================================================

class Security(Base):
    def test_01_unknown_device_gets_nothing(self):
        start = ENC["start"]
        tree = lambda: sorted(os.path.join(d, f) for d, _, fs in os.walk(os.environ["USERPROFILE"]) for f in fs)
        before = tree()
        ghost = secrets.token_hex(32)
        for m, path, body in (("GET", "/stream", None), ("GET", "/host/info", None), ("POST", "/files/put", b"abc"),
                              ("POST", "/ctl/open", b"{}"), ("POST", "/ctl/events", b"{}"), ("GET", "/files/list", None),
                              ("GET", "/files/get", None), ("GET", "/", None), ("GET", "/nothing", None)):
            ex = {"bh": hashlib.sha256(body).hexdigest()} if body is not None and path != "/files/put" else {}
            if path == "/files/put":
                ex = {"name": "a", "size": "3", "sha": hashlib.sha256(body).hexdigest()}
            p = {"d": "ghost", "n": str(nxt()), "a": ADDR} | ex
            p["s"] = sig(ghost, path, p)
            st, text = http_call(m, path + "?" + urlencode(p, quote_via=quote), body)
            self.assertEqual((st, text), (403, b"unknown device"), (m, path))
            reset_limits()
        self.assertEqual(ENC["start"], start)  # кодер не запускался
        self.assertFalse(server.clients)
        self.assertEqual(tree(), before)  # на диске ничего не появилось
        self.assertEqual(http_call("GET", "/update/")[0] in (200, 404, 403), True)  # просто не падает

    def test_02_known_ip_without_binding_and_tampering(self):
        b = Board("devA")
        self.assertEqual(http_call("GET", "/stream")[0], 403)  # тот же IP 127.0.0.1, что и у привязанной платы
        self.assertEqual(http_call("GET", "/stream?d=devA")[1], b"bad sig")
        self.assertEqual(http_call("GET", "/stream?d=devA&n=1&s=" + "0" * 64)[1], b"bad sig")
        self.assertEqual(b.call("GET", "/stream", key="ff" * 32)[1], b"bad sig")  # чужой ключ
        u = b.url("/host/info")
        self.assertEqual(http_call("GET", u.replace("/host/info", "/stream"))[1], b"bad sig")  # подпись от другого пути
        self.assertEqual(http_call("GET", re.sub(r"(?<=[?&])n=\d+", f"n={nxt()}", u))[1], b"bad sig")  # n подменён
        self.assertEqual(b.call("GET", "/host/info")[0], 200)  # а свой запрос проходит
        for i in range(11):  # >10 неудач за минуту с IP -> 429, и это тоже для законного запроса
            http_call("GET", f"/stream?d=x{i}&n=1&s=" + "0" * 64)
        self.assertEqual(b.call("GET", "/host/info")[0], 429)

    def test_03_forged_name_and_dev_id(self):
        a = Board("devA", "Каб А")
        HOST.open_pairing()
        r = pair_http("devB", "Каб А")  # то же имя
        self.assertEqual(sorted(d["dev_id"] for d in HOST.devices()), ["devA", "devB"])
        self.assertEqual(http_call("GET", a.url("/host/info", dev="Каб А"))[1], b"unknown device")  # имя - не идентификатор
        self.assertEqual(http_call("GET", a.url("/host/info", key=r["key"]))[1], b"bad sig")  # ключ B под именем A
        HOST.open_pairing()
        r2 = pair_http("x" * 5, "n\x00a\x1bme\n" + "я" * 200, decide=True)
        n = HOST.devs["xxxxx"]["name"]
        self.assertTrue(len(n) <= 60 and not any(ord(c) < 32 for c in n), repr(n))
        # чужой dev_id при открытом окне: Host показывает "заменяет доску", отказ не отбирает ключ
        HOST.open_pairing()
        old = a.key
        d = pair_http("devA", "Захватчик", decide=None)
        wait(lambda: HOST.pairing_state()["pending"])
        p = HOST.pairing_state()["pending"]
        self.assertEqual(p["replaces"]["name"], "Каб А")
        HOST.deny(p["pair_id"])
        d["th"].join(5)
        self.assertEqual(http_call("GET", a.url("/host/info"))[0], 200)
        self.assertEqual(HOST.devs["devA"]["key"], old)
        # одобрено -> старый ключ мёртв, права по умолчанию
        HOST.set_perms("devA", ["view", "control"])
        HOST.open_pairing()
        d = pair_http("devA", "Захватчик")
        self.assertEqual(http_call("GET", a.url("/host/info"))[1], b"bad sig")
        self.assertEqual(HOST.devs["devA"]["perms"], list(host.DEFAULT_PERMS))

    def test_04_replay(self):
        b = Board("devA", perms=["view", "control", "files_put"])
        self.assertEqual(b.call("POST", "/ctl/open", body=b'{"session":"s1"}')[0], 200)
        body = b'{"session":"s1","events":[{"t":"hb"}]}'
        u = b.url("/ctl/events", {"bh": hashlib.sha256(body).hexdigest()})
        self.assertEqual(http_call("POST", u, body)[0], 200)
        self.assertEqual(http_call("POST", u, body), (403, b"bad sig"))
        data = b"payload"
        q = {"name": "r.txt", "size": "7", "sha": hashlib.sha256(data).hexdigest()}
        u = b.url("/files/put", q)
        self.assertEqual(http_call("POST", u, data)[0], 200)
        self.assertEqual(http_call("POST", u, data), (403, b"bad sig"))
        self.assertEqual(os.listdir(b.received()), ["r.txt"])
        # старый номер вне окна 120 с, даже с верной подписью
        self.assertEqual(b.call("GET", "/host/info", n=nxt() - 200_000_000)[1], b"bad sig")

    def test_05_control_without_perm_when_view_present(self):
        b = Board("devA", perms=["view"])
        for path in ("/ctl/open", "/ctl/events", "/ctl/close"):
            self.assertEqual(b.call("POST", path, body=b'{"session":"s1","events":[{"t":"down","b":"l","x":.5,"y":.5}]}'),
                             (403, b"no permission: control"), path)
        self.assertIsNone(server.ctl_dev)  # Controller даже не создан
        self.assertEqual(SENT, [])
        self.assertTrue(HOST.control_free())

    def test_06_video_without_view(self):
        b = Board("devA", perms=["audio", "files_put"])
        start = ENC["start"]
        self.assertEqual(b.call("GET", "/stream"), (403, b"no permission: view"))
        self.assertEqual((ENC["start"], len(server.clients)), (start, 0))
        self.assertEqual(b.call("GET", "/host/info")[0], 200)  # info доступен любому действующему (§6)

    def test_07_audio_only_with_audio_perm_and_revoke_midstream(self):
        b = Board("devA", perms=["view"])
        server.audio_pids.clear()
        server.audio_pids.add(0x101)
        c, r = b.stream()
        self.assertEqual(r.status, 200)
        v = stream_viewer("devA")
        server.push(v, pkt(0x100) + pkt(0x101) + pkt(0x100))
        self.assertEqual(r.read(376), pkt(0x100) * 2)  # аудио-PID не приходит
        HOST.set_perms("devA", ["view", "audio"])
        server.push(v, pkt(0x101) + pkt(0x100))
        self.assertEqual(r.read(376), pkt(0x101) + pkt(0x100))
        HOST.set_perms("devA", ["view"])  # забрали audio на лету
        server.push(v, pkt(0x101) + pkt(0x100))
        self.assertEqual(r.read(188), pkt(0x100))
        c.close()

    def test_08_files_without_perm(self):
        b = Board("devA", perms=["view", "files_get"])
        self.assertEqual(b.put("a.txt", b"abc"), (403, b"no permission: files_put"))
        self.assertFalse(os.path.exists(b.received()))
        self.assertEqual(http_call("POST", "/files/put?name=a&size=3&sha=" + "0" * 64, b"abc")[0], 403)

    def test_09_pairing_code_rules(self):
        # истёк
        HOST.open_pairing()
        HOST.win["expires"] = time.time() - 1
        self.assertEqual(pair_http("d1", "n")["body"], b"pairing off")
        # истёк между begin и finish
        reset_limits()
        HOST.open_pairing()
        d = pair_http("d1", "n", decide=None, before=lambda: HOST.win.__setitem__("expires", time.time() - 1))
        d["th"].join(5)
        self.assertEqual(d["res"]["r"], (403, b"pairing off"))
        # повторное использование
        reset_limits()
        HOST.open_pairing()
        code = HOST.win["code"]
        self.assertEqual(pair_http("d1", "n")["st"], 200)
        self.assertEqual(pair_http("d2", "n", code=code)["body"], b"pairing off")
        self.assertEqual(HOST.devices()[0]["dev_id"], "d1")
        # v1.2: не более 3 /pair/begin за окно (PAIR_BEGINS). Три неверных - четвёртая попытка (даже с верным кодом) получает pairing busy
        reset_limits()
        HOST.open_pairing()
        code = HOST.win["code"]
        wrong = "000000" if code != "000000" else "111111"
        for i in range(3):
            r = pair_http(f"w{i}", "n", code=wrong)
            self.assertEqual((r["st"], r["body"]), (403, b"bad code"), i)
        self.assertEqual(pair_http("w9", "n", code=code)["body"], b"pairing busy")
        self.assertEqual([d["dev_id"] for d in HOST.devices()], ["d1"])
        # N1: чужой IP тремя begin (мусорный A=2) гасит окно только для себя; законная плата с другого IP проходит
        reset_limits()
        HOST.open_pairing()
        for i in range(3):
            http_call("POST", "/pair/begin", b'{"dev_id":"junk","A":"2"}', src="127.0.0.2")
        self.assertEqual(http_call("POST", "/pair/begin", b'{"dev_id":"junk","A":"2"}', src="127.0.0.2")[1], b"pairing busy")
        self.assertEqual(pair_http("legit", "n")["st"], 200)
        # две платы (разные IP) с верным кодом одновременно: код одноразовый, ожидающий запрос один
        reset_limits()
        HOST.open_pairing()
        got = {}

        def second():
            try:
                got["y"] = pair_http("p2", "n", decide=None, src="127.0.0.2")
            except OSError as e:
                got["err"] = e
        x = pair_http("p1", "n", decide=None, before=lambda: (second(), wait(lambda: HOST.pairing_state()["pending"] or "err" in got)))
        if "err" in got:
            print("  [пропущено: нельзя привязать источник 127.0.0.2:", got["err"], "]")
            x["th"].join(5)
        else:
            x["th"].join(5)
            self.assertEqual(x["res"]["r"], (403, b"pairing off"))  # код уже потрачен второй платой
            self.assertEqual(HOST.pairing_state()["pending"]["name"], "n")
            HOST.deny(HOST.pairing_state()["pending"]["pair_id"])
            got["y"]["th"].join(5)
        # доска не знает код
        reset_limits()
        HOST.open_pairing()
        r = pair_http("q1", "n", decide=None, code="999999" if HOST.win["code"] != "999999" else "888888")
        r["th"].join(5)
        self.assertEqual(r["res"]["r"], (403, b"bad code"))
        # SAS сошёлся бы у обеих сторон при верном коде
        HOST.open_pairing()
        r = pair_http("s1", "n", decide=None)
        wait(lambda: HOST.pairing_state()["pending"])
        self.assertEqual(HOST.pairing_state()["pending"]["sas"], r["sas"])
        HOST.deny(HOST.pairing_state()["pending"]["pair_id"])
        r["th"].join(5)

    def test_10_corrupt_and_truncated_files(self):
        b = Board("devA")
        data = os.urandom(5000)
        for sha, st in (("0" * 64, 422), (hashlib.sha256(data).hexdigest()[:-1], 400), ("zz" * 32, 400), ("", 400)):
            self.assertEqual(b.put("c.bin", data, sha=sha)[0], st, sha)
        self.assertEqual(os.listdir(b.received()), [])
        # тело короче заявленного и обрыв: ни файла, ни .part
        sha = hashlib.sha256(data).hexdigest()
        u = b.url("/files/put", {"name": "short.bin", "size": "5000", "sha": sha})
        s = socket.create_connection(("127.0.0.1", PORT), timeout=5)
        s.sendall(f"POST {u} HTTP/1.1\r\nHost: x\r\nContent-Length: 5000\r\n\r\n".encode() + data[:100])
        s.close()
        time.sleep(0.5)
        wait(lambda: not server.httpd.per_ip, 5)
        self.assertEqual(os.listdir(b.received()), [])
        # дубль ключей query и Content-Length != size
        self.assertEqual(http_call("POST", u + "&size=5000", data)[1], b"bad sig")
        self.assertEqual(b.put("m.bin", data, size=4999), (400, b"size mismatch"))

    def test_11_file_name_attacks(self):
        b = Board("devA", "../../evil")  # даже имя доски - попытка выйти из папки
        data = b"xyz"
        cases = {"../../x.txt": "x.txt", "..\\..\\x2.txt": "x2.txt", "C:\\Windows\\System32\\drv.dll": "drv.dll",
                 "\\\\srv\\share\\unc.txt": "unc.txt", "CON": "_CON", "nul.txt": "_nul.txt", "a:b.txt": "a_b.txt",
                 "a.txt:stream": "a.txt_stream", "trail. . ": "trail", "n\x00m.txt": "n_m.txt", "doc\u202etxt.exe": "doctxt.exe",
                 "COM\u00b9.txt": "_COM\u00b9.txt", "/etc/passwd": "passwd", "~/x": "x"}
        for n, want in cases.items():
            st, text = b.put(n, data)
            self.assertEqual((st, json.loads(text)["name"]), (200, want), repr(n))
        st, text = b.put("x" * 300 + ".pdf", data)
        self.assertLessEqual(len(json.loads(text)["name"]), 120)
        for bad in ("..", "...", "", "/", "a/", " . "):
            self.assertEqual(b.put(bad, data)[0], 400, repr(bad))
        # ничего не создано вне CaspianShare\Received, и всё внутри папки платы
        prof = os.environ["USERPROFILE"]
        base = os.path.realpath(os.path.join(prof, "CaspianShare", "Received"))
        files = [os.path.join(d, f) for d, _, fs in os.walk(prof) for f in fs]
        self.assertTrue(files)
        for f in files:
            self.assertTrue(os.path.realpath(f).startswith(base + os.sep), f)
        self.assertIn(host.clean_name("../../evil"), os.listdir(base))
        self.assertFalse([f for f in files if f.endswith(".part")])
        self.assertFalse(os.path.exists(os.path.join(ROOT, "x.txt")) or os.path.exists(os.path.join(ROOT, "evil")))

    def test_12_malformed_input_never_500(self):
        b = Board("devA", perms=["view", "control", "files_put"])
        b.call("POST", "/ctl/open", body=b'{"session":"s1"}')
        logp = server.LOG
        log0 = os.path.getsize(logp) if os.path.exists(logp) else 0
        big = b"X" * 70000
        cases = [
            b"\x00\x01\x02garbage\r\n\r\n",
            b"GET /" + big + b" HTTP/1.1\r\n\r\n",
            b"GET / HTTP/1.1\r\nX: " + big + b"\r\n\r\n",
            b"GET / HTTP/1.1\r\n" + b"".join(b"H%d: v\r\n" % i for i in range(150)) + b"\r\n",
            b"POST /pair/begin HTTP/1.0\r\nContent-Length: abc\r\n\r\n",
            b"POST /pair/begin HTTP/1.0\r\nContent-Length: -1\r\n\r\n",
            b"POST /ctl/events HTTP/1.0\r\nContent-Length: 99999999999999999999\r\n\r\n",
            b"POST /files/put HTTP/1.0\r\n\r\n",
            b"GET /stream?d=%zz&n=%ff&s=%\r\n\r\n",
            b"GET /stream?d=a&d=b&n=1&n=2 HTTP/1.1\r\n\r\n",
            b"\xff\xfe\xfd\r\n\r\n",
            b"GET /host/info HTTP/9.9\r\n\r\n",
            b"TRACE / HTTP/1.1\r\n\r\n",
            b"POST /host/info HTTP/1.1\r\nContent-Length: 0\r\n\r\n",
        ]
        for c in cases:
            st = status_of(raw(c))
            self.assertNotEqual(st, 500, c[:60])
            reset_limits()
        # окно открыто: мусор в теле /pair/*
        HOST.open_pairing()
        for body in (b"not json", b"[1,2,3]", b'"str"', b"null", b"", b'{"dev_id": {"a":1}, "A": [1]}', b'{"A": "' + b"f" * 600 + b'"}',
                     b'{"dev_id":"d","A":"2","name":"' + b"\xff\xfe".decode("latin1").encode("utf-8") + b'"}', b"\xff\xfe\x00"):
            st, text = http_call("POST", "/pair/begin", body)
            self.assertIn(st, (200, 400, 403, 429), (body[:40], st, text))
            st, text = http_call("POST", "/pair/finish", body)
            self.assertIn(st, (400, 403, 429), (body[:40], st, text))
            HOST.open_pairing()
        # подписанные /ctl/events с мусорным телом
        for body, ok in ((b"not json", 400), (b"[1]", 400), (b'{"session":"s1","events":"x"}', 200), (b'{"session":"s1","events":[1,"a",null,[],{"t":"move","x":"a"}]}', 200),
                         (b'{"session":"s1","events":[{"t":"scroll","dy":1e999},{"t":"move","x":NaN,"y":0}]}', 200),
                         (b'{"session":"s1","events":[' + b'{"t":"hb"},' * 3000 + b'{"t":"hb"}]}', 200), (b'{"session":"' + b"s" * 5000 + b'"}', 409), (b'{}', 400)):
            st, text = b.call("POST", "/ctl/events", body=body)
            self.assertEqual(st, ok, (body[:50], text))
        # сервер жив, в журнале нет трассировок
        self.assertEqual(b.call("GET", "/host/info")[0], 200)
        tail = open(logp, encoding="utf-8").read()[log0:] if os.path.exists(logp) else ""
        self.assertNotIn("ошибка запроса", tail)

    def test_13_revoke_during_stream(self):
        for how in ("remove", "block", "perms", "kick"):
            b = Board("devR", perms=list(host.DEFAULT_PERMS))
            c, r = b.stream()
            self.assertEqual(r.status, 200)
            stream_viewer("devR")
            t0 = time.time()
            if how == "remove":
                HOST.remove("devR")
            elif how == "block":
                HOST.block("devR", True)
            elif how == "perms":
                HOST.set_perms("devR", ["audio"])  # потеряно view
            else:
                HOST.kick("devR")
            try:
                data = r.read()
            except (ConnectionError, http.client.HTTPException, socket.timeout):
                data = b""
            self.assertEqual(data, b"", how)
            self.assertLess(time.time() - t0, 2, how)
            self.assertTrue(wait(lambda: not server.clients), how)  # поток снят с очереди рассылки
            c.close()
            if how != "remove":
                HOST.remove("devR")

    def test_14_revoke_during_control_releases_buttons(self):
        for how in ("remove", "block", "no_control", "stop", "close", "timeout"):
            SENT.clear()
            b = Board("devC", perms=["view", "control"])
            self.assertEqual(b.call("POST", "/ctl/open", body=b'{"session":"s1","mode":"direct"}')[0], 200)
            ev = {"session": "s1", "events": [{"t": "down", "b": "l", "x": .5, "y": .5}, {"t": "down", "b": "r", "x": .5, "y": .5},
                                              {"t": "key", "vk": "SHIFT", "down": True}, {"t": "key", "vk": "A", "down": True}]}
            self.assertEqual(json.loads(b.call("POST", "/ctl/events", body=json.dumps(ev).encode())[1])["applied"], 4, how)
            self.assertFalse(HOST.control_free())
            SENT.clear()
            if how == "remove":
                HOST.remove("devC")
            elif how == "block":
                HOST.block("devC", True)
            elif how == "no_control":
                HOST.set_perms("devC", ["view"])
            elif how == "stop":
                HOST.stop_control()
            elif how == "close":
                self.assertEqual(b.call("POST", "/ctl/close", body=b'{"session":"s1"}')[0], 200)
            else:
                old, host.CTL_TIMEOUT = host.CTL_TIMEOUT, 0.1
                try:
                    time.sleep(0.3)
                    HOST.sweep()
                finally:
                    host.CTL_TIMEOUT = old
            mf, kr = mouse_flags(), key_recs()
            self.assertIn(inputctl.LUP, mf, how)  # обе кнопки мыши и клавиши отпущены
            self.assertIn(inputctl.RUP, mf, how)
            self.assertIn((0x10, inputctl.KUP), kr, how)
            self.assertIn((0x41, inputctl.KUP), kr, how)
            self.assertTrue(HOST.control_free(), how)
            if how in ("remove", "block", "no_control", "stop", "timeout"):  # после отзыва события не принимаются
                st, text = b.call("POST", "/ctl/events", body=json.dumps(ev).encode())
                self.assertEqual(st, 403 if how in ("remove", "block", "no_control") else 409, (how, st, text))
            if how != "remove":
                HOST.remove("devC")

    def test_16_mutual_x(self):
        b = Board("devA")
        c = secrets.token_hex(16)
        st, body = b.call("GET", "/host/info", {"c": c})
        x = json.loads(body)["x"]
        self.assertEqual(x, hmac.new(b.key.encode(), f"host|{c}|{ADDR}".encode(), hashlib.sha256).hexdigest())
        self.assertNotIn(b.key, body.decode())
        c2 = secrets.token_hex(16)
        self.assertNotEqual(json.loads(b.call("GET", "/host/info", {"c": c2})[1])["x"], x)
        for bad in (None, "", "A" * 32, "a" * 31, "a" * 33, "zz" * 16):
            st, text = b.call("GET", "/host/info", {"c": bad} if bad is not None else None, auto_c=False)
            self.assertEqual((st, text), (400, b"bad c"), bad)
        # x привязан к a: один и тот же c, другой a - другой x (и сам запрос с чужим a отвергается)
        self.assertEqual(b.call("GET", "/host/info", {"c": c}, a="10.9.9.9:" + str(PORT)), (403, b"bad addr"))



# =====================================================================
# Найденные дефекты (тесты падают, пока дефект не исправлен)
# =====================================================================

class KnownIssues(Base):
    def test_deep_json_is_400_not_500(self):
        b = Board("devA", perms=["view", "control"])
        b.call("POST", "/ctl/open", body=b'{"session":"s1"}')
        for deep in (b"[" * 30000, b'{"a":' * 5000):
            st, text = b.call("POST", "/ctl/events", body=deep)
            self.assertNotEqual(st, 500, f"/ctl/events: глубокий JSON ({len(deep)} байт, подписан) даёт 500")

    def test_large_refused_upload_still_gets_answer(self):
        """Доска шлёт большой файл, на который нет права: Host отвечает 403 до чтения тела. Видит ли доска причину? Плата 5 попыток по 8 МБ."""
        b = Board("devA", perms=["view"])
        data = os.urandom(8 << 20)
        q = {"name": "big.bin", "size": str(len(data)), "sha": hashlib.sha256(data).hexdigest()}
        got = []
        for _ in range(5):
            c = http.client.HTTPConnection("127.0.0.1", PORT, timeout=15)
            try:
                c.request("POST", b.url("/files/put", q), body=data)
                r = c.getresponse()
                got.append((r.status, r.read()))
            except (ConnectionError, http.client.HTTPException, socket.timeout) as e:
                got.append(("reset", type(e).__name__))
            finally:
                c.close()
            reset_limits()
        print("  [INFO] 8 МБ в отказавший /files/put, 5 попыток:", got)
        self.assertEqual(got, [(403, b"no permission: files_put")] * 5, "доска не всегда видит причину отказа (иногда обрыв соединения вместо 403)")


if __name__ == "__main__":
    unittest.main(verbosity=2)
