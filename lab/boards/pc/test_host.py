"""python pc/test_host.py - Host-сторона привязок: векторы протокола, сценарии безопасности, HTTP-проверка server.H."""
import hashlib, hmac, http.client, io, json, os, shutil, socket, sys, tempfile, threading, time, unittest
from http.server import ThreadingHTTPServer
from urllib.parse import quote, urlencode

ROOT = tempfile.mkdtemp()
os.environ["APPDATA"] = os.path.join(ROOT, "appdata")  # не трогать настоящие ключи и журнал
os.environ["USERPROFILE"] = os.path.join(ROOT, "profile")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import host
from host import Deny, Host

V = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "docs", "protocol-vectors.json"), encoding="utf-8"))
IP = "10.0.0.5"


class Clock:
    def __init__(self):
        self.t = 1_800_000_000.0

    def __call__(self):
        return self.t


def new_host(clock=None, logs=None, d=None):
    return Host(dir=d or tempfile.mkdtemp(dir=ROOT), log=(lambda k, t: logs.append((k, t))) if logs is not None else None,
                name=lambda: "ПК учителя", now=clock or time.time)


def board_pair(h, dev_id="dev1", name="Кабинет 605", ip=IP, code=None, approve=True, finish=True):
    """Доска на стороне теста, независимо от host.py считает HMAC. Возвращает (K_hex | результат finish, поток)."""
    x, A = host.dh_keypair()
    b = h.pair_begin({"dev_id": dev_id, "name": name, "model": "Maxon", "app": "1.0", "A": A}, ip)
    S = host.dh_secret(x, b["B"])
    T = f"caspian-pair-v1|{b['pair_id']}|{b['nh']}|{A}|{b['B']}"
    mk = hmac.new(S, f"mk|{code or h.win['code']}|{T}".encode(), hashlib.sha256).digest()
    proof = hmac.new(mk, f"board|{T}".encode(), hashlib.sha256).hexdigest()
    out = {}

    def run():
        try:
            out["r"] = h.pair_finish({"pair_id": b["pair_id"], "proof": proof}, ip)
        except Deny as e:
            out["r"] = e

    th = threading.Thread(target=run)
    th.start()
    if not finish:
        return out, th
    for _ in range(200):
        if h.pairing_state()["pending"] or not th.is_alive():
            break
        time.sleep(0.01)
    if approve is not None and h.pairing_state()["pending"]:
        (h.approve if approve else h.deny)(h.pairing_state()["pending"]["pair_id"])
    th.join(5)
    r = out["r"]
    if isinstance(r, dict) and r.get("status") == "ok":
        wrap = hmac.new(mk, f"wrap|{T}".encode(), hashlib.sha256).digest()
        assert hmac.compare_digest(r["tag"], hmac.new(mk, f"host|{r['ct']}|{T}|{h.host_id}".encode(), hashlib.sha256).hexdigest())
        return bytes(a ^ c for a, c in zip(bytes.fromhex(r["ct"]), wrap)).hex(), th
    return r, th


def paired(h, dev_id="dev1", name="Кабинет 605"):
    h.open_pairing()
    return board_pair(h, dev_id, name)[0]


_n = [1_700_000_000_000_000]


def req(dev_id, key, path, extra=None, n=None):
    _n[0] += 1
    p = {"d": dev_id, "n": str(n or _n[0])} | (extra or {})
    return p | {"s": host.sign(key, path, p)}


class Vectors(unittest.TestCase):
    def test_vectors(self):
        a, b = int(V["a_hex"], 16), int(V["b_hex"], 16)
        self.assertEqual(host.DH_P, int(open(os.path.join(os.path.dirname(host.__file__), "..", "docs", "dh-prime.hex")).read().strip(), 16))
        self.assertEqual(format(pow(2, a, host.DH_P), "x"), V["A"])
        self.assertEqual(format(pow(2, b, host.DH_P), "x"), V["B"])
        S = host.dh_secret(b, V["A"])
        self.assertEqual(hashlib.sha256(S).hexdigest(), V["shared_sha256"])
        T = host.pair_T(V["pair_id"], V["nh"], V["A"], V["B"])
        self.assertEqual(T, V["T"])
        mk = host.pair_mk(S, V["code"], T)
        self.assertEqual(mk.hex(), V["mk"])
        self.assertEqual(host.pair_proof(mk, T), V["proof_board"])
        ct, tag = host.pair_wrap(mk, T, V["host_id"], bytes.fromhex(V["K"]))
        self.assertEqual((ct, tag), (V["ct"], V["tag"]))
        self.assertEqual(host.pair_sas(mk, T), V["sas"])  # v1.2: SAS от mk, не от S
        self.assertEqual(f"{int.from_bytes(hmac.new(mk, b'sas|' + T.encode(), hashlib.sha256).digest()[:4], 'big') % 10000:04d}", V["sas"])
        self.assertNotEqual(host.pair_sas(S, T), V["sas"])
        self.assertEqual(host.mutual(V["K"], "host", V["resp_c"], V["resp_a"]), V["resp_host_x"])
        self.assertEqual(host.mutual(V["K"], "board", V["resp_c"], V["resp_a"]), V["resp_board_x"])
        self.assertEqual(host.canon(V["req_path"], V["req_params"]), V["req_canon"])
        self.assertEqual(host.sign(V["K"], V["req_path"], V["req_params"]), V["req_sig"])

    def test_dh_bad_peer(self):
        for bad in ("0", "1", format(host.DH_P - 1, "x"), format(host.DH_P, "x"), "", "ABC", "0abc", "zz"):
            with self.assertRaises(ValueError):
                host.dh_secret(5, bad)


class Auth(unittest.TestCase):
    def setUp(self):
        self.clock, self.logs = Clock(), []
        self.h = new_host(self.clock, self.logs)
        self.key = paired(self.h)

    def chk(self, path="/stream", perm=None, **kw):
        extra = kw.pop("extra", None)
        p = req("dev1", self.key, path, extra, kw.pop("n", None))
        return self.h.check(path, p, IP, perm, kw.pop("sha", None))

    def err(self, **kw):
        with self.assertRaises(Deny) as c:
            self.chk(**kw)
        return c.exception

    def test_ok(self):
        d = self.chk(perm="view")
        self.assertEqual(d["dev_id"], "dev1")
        self.assertNotIn("key", d)

    def test_unknown_device(self):
        with self.assertRaises(Deny) as c:
            self.h.check("/stream", req("nope", self.key, "/stream"), IP)
        self.assertEqual((c.exception.code, c.exception.text), (403, "unknown device"))

    def test_bad_sig_replay_stale(self):
        p = req("dev1", self.key, "/stream")
        self.h.check("/stream", p, IP)
        for bad in (p, p | {"s": "0" * 64}, {k: v for k, v in p.items() if k != "s"}):
            with self.assertRaises(Deny) as c:
                self.h.check("/stream", bad, IP)
            self.assertEqual(c.exception.text, "bad sig")
        with self.assertRaises(Deny):  # подпись другим ключом
            self.h.check("/stream", req("dev1", "ff" * 32, "/stream"), IP)
        with self.assertRaises(Deny):  # подпись для другого пути
            self.h.check("/host/info", req("dev1", self.key, "/stream"), IP)
        top = _n[0] + 10
        self.chk(n=top)
        self.assertEqual(self.err(n=top - 130_000_000).text, "bad sig")  # старше окна 120 с
        self.chk(n=top - 60_000_000)  # внутри окна, но ещё не встречался - принимаем
        self.assertEqual(self.err(n=top - 60_000_000).text, "bad sig")  # повтор
        self.assertEqual(self.err(extra={"n": "x"}, n="1").text, "bad sig")

    def local(self, a, local=(IP, 8765), **kw):
        p = req("dev1", self.key, "/stream", {"a": a} if a is not None else None, kw.get("n"))
        return self.h.check("/stream", p, IP, None, None, local), p

    def test_addr_binding(self):
        self.local("10.0.0.9:8765", ("10.0.0.9", 8765))  # ip и порт совпали
        self.h._ips = (time.monotonic(), {"10.0.0.9", "10.0.0.10", "127.0.0.1"})
        self.local("10.0.0.10:8765", ("10.0.0.9", 8765))  # другой собственный ЛВС-адрес ПК
        self.local("127.0.0.1:8765", ("127.0.0.1", 8765))  # loopback - только если и соединение по loopback
        n0 = len(self.logs)
        for a, loc in (("127.0.0.1:8765", ("10.0.0.9", 8765)),  # loopback в a, а соединение пришло по сети
("10.0.0.9:9999", ("10.0.0.9", 8765)),  # порт не тот
                       ("10.9.9.9:8765", ("10.0.0.9", 8765)),  # чужой ip (подделанный Host пересылает запрос настоящему)
                       (None, ("10.0.0.9", 8765)), ("", ("10.0.0.9", 8765)), ("8765", ("10.0.0.9", 8765))):
            with self.assertRaises(Deny) as c:
                self.local(a, loc)
            self.assertEqual((c.exception.code, c.exception.text), (403, "bad addr"))
        bad = [x for x in self.logs[n0:] if x[0] == "security"]
        self.assertEqual(len(bad), 6)  # по одной записи на событие, ключ в журнал не попал
        self.assertNotIn(self.key, json.dumps(self.logs))
        # номер при bad addr не потрачен: тот же запрос, пришедший на правильный адрес, проходит
        p = req("dev1", self.key, "/stream", {"a": "10.0.0.9:8765"})
        with self.assertRaises(Deny):
            self.h.check("/stream", p, IP, None, None, ("10.0.0.9", 1111))
        self.h.check("/stream", p, IP, None, None, ("10.0.0.9", 8765))
        # bad addr считается неудачей по IP
        for _ in range(11):
            try:
                self.local("1.1.1.1:1", ("10.0.0.9", 8765))
            except Deny:
                pass
        with self.assertRaises(Deny) as c:
            self.local("10.0.0.9:8765", ("10.0.0.9", 8765))
        self.assertEqual(c.exception.code, 429)

    def test_non_hex_sig_is_bad_sig(self):
        for s in ("я" * 64, "G" * 64, "A" * 64, "0" * 63, "", "\u0663" * 64):
            p = req("dev1", self.key, "/stream")
            with self.assertRaises(Deny) as c:
                self.h.check("/stream", p | {"s": s}, IP)
            self.assertEqual((c.exception.code, c.exception.text), (403, "bad sig"))
        for bh in ("я" * 64, "0" * 10, "A" * 64):
            p = req("dev1", self.key, "/ctl/events", {"bh": bh})
            with self.assertRaises(Deny) as c:
                self.h.check("/ctl/events", p, IP, None, hashlib.sha256(b"x").hexdigest())
            self.assertEqual(c.exception.text, "bad sig")

    def test_body_read_only_after_sig(self):
        called = []
        with self.assertRaises(Deny):
            self.h.check("/ctl/events", req("dev1", "ff" * 32, "/ctl/events"), IP, None, lambda: called.append(1) or "0" * 64)
        self.assertEqual(called, [])
        body = b"{}"
        sha = hashlib.sha256(body).hexdigest()
        self.h.check("/ctl/events", req("dev1", self.key, "/ctl/events", {"bh": sha}), IP, None, lambda: called.append(1) or sha)
        self.assertEqual(called, [1])

    def test_body_hash(self):
        body = b'{"a":1}'
        sha = hashlib.sha256(body).hexdigest()
        self.chk("/ctl/events", extra={"bh": sha}, sha=sha)
        self.assertEqual(self.err(path="/ctl/events", extra={"bh": sha}, sha=hashlib.sha256(b"x").hexdigest()).text, "bad sig")
        self.assertEqual(self.err(path="/ctl/events", sha=sha).text, "bad sig")  # bh нет в подписи

    def test_no_perm_and_default_perms(self):
        e = self.err(perm="control")
        self.assertEqual((e.code, e.text), (403, "no permission: control"))
        self.assertEqual(self.h.devices()[0]["perms"], list(host.DEFAULT_PERMS))
        self.h.set_perms("dev1", ["view", "control", "bogus"])
        self.assertEqual(self.chk(perm="control")["perms"], ["view", "control"])
        self.assertEqual(self.err(perm="audio").text, "no permission: audio")

    def test_block_remove_expire(self):
        self.h.block("dev1", True)
        self.assertEqual(self.err().text, "blocked")
        self.h.block("dev1", False)
        self.chk()
        self.h.devs["dev1"]["expires"] = self.clock.t + 10
        self.chk()
        self.clock.t += 11
        self.assertEqual(self.err().text, "expired")
        self.h.remove("dev1")
        self.assertEqual(self.err().text, "unknown device")

    def test_ip_limit(self):
        for i in range(10):
            with self.assertRaises(Deny) as c:
                self.h.check("/stream", req("x", "k", "/stream"), "9.9.9.9")
            self.assertEqual(c.exception.code, 403)
        with self.assertRaises(Deny):
            self.h.check("/stream", req("x", "k", "/stream"), "9.9.9.9")  # 11-я
        with self.assertRaises(Deny) as c:  # теперь даже верный запрос с этого IP - 429
            self.h.check("/stream", req("dev1", self.key, "/stream"), "9.9.9.9")
        self.assertEqual(c.exception.code, 429)
        self.chk()  # другой IP не затронут
        self.clock.t += 61
        self.h.check("/stream", req("dev1", self.key, "/stream"), "9.9.9.9")

    def test_maxn_persists_across_restart(self):
        top = _n[0] + 1000
        p1, p2 = req("dev1", self.key, "/stream", n=top), req("dev1", self.key, "/stream", n=top + 5_000_000)
        self.h.check("/stream", p1, IP)
        self.h.check("/stream", p2, IP)  # maxn уходит на диск
        h2 = Host(dir=self.h.dir, now=self.clock)
        for p in (p1, p2):  # перехваченные запросы после перезапуска не повторить
            with self.assertRaises(Deny):
                h2.check("/stream", p, IP)
        h2.check("/stream", req("dev1", self.key, "/stream", n=top + 20_000_000), IP)
        self.assertEqual(h2.host_id, self.h.host_id)

    def test_secrets_not_in_log_or_listing(self):
        code = self.h.open_pairing()["code"]
        k2 = board_pair(self.h, "dev2", "Другая")[0]
        self.h.open_pairing()
        board_pair(self.h, "dev3", code="000000" if code != "000000" else "111111", approve=None)  # неверный код тоже в журнал
        with self.assertRaises(Deny):
            self.h.check("/stream", req("dev2", "aa" * 32, "/stream"), IP)
        blob = json.dumps(self.logs, ensure_ascii=False) + json.dumps(self.h.devices(), ensure_ascii=False)
        for secret in (self.key, k2, code, self.h.devs["dev1"]["key"], self.h.devs["dev2"]["key"]):
            self.assertNotIn(secret, blob)
        self.assertTrue(self.logs)

    def test_devices_api(self):
        self.h.rename("dev1", "  Актовый\nзал ", "A1")
        d = self.h.devices()[0]
        self.assertEqual((d["name"], d["room"], d["online"]), ("Актовый зал", "A1", False))
        with open(self.h._pdir, encoding="utf-8") as f:  # на диске
            self.assertEqual(json.load(f)["dev1"]["name"], "Актовый зал")
        self.assertFalse(os.path.exists(self.h._pdir + ".tmp"))


class Pairing(unittest.TestCase):
    def setUp(self):
        self.clock = Clock()
        self.h = new_host(self.clock)

    def begin(self, **kw):
        return board_pair(self.h, **kw)

    def test_off(self):
        with self.assertRaises(Deny) as c:
            self.h.pair_begin({"dev_id": "d", "A": "2"}, IP)
        self.assertEqual((c.exception.code, c.exception.text), (403, "pairing off"))

    def test_ok_and_key_works(self):
        st = self.h.open_pairing()
        self.assertEqual(len(st["code"]), 6)
        self.assertTrue(self.h.pairing_state()["open"])
        k, _ = self.begin()
        self.assertEqual(len(k), 64)
        p = req("dev1", k, "/host/info")
        self.assertEqual(self.h.check("/host/info", p, IP, "view")["name"], "Кабинет 605")
        self.assertFalse(self.h.pairing_state()["open"])  # одно использование
        self.assertIsNone(self.h.pairing_state()["pending"])

    def test_pending_info(self):
        self.h.open_pairing()
        out, th = self.begin(finish=False)
        for _ in range(200):
            if self.h.pairing_state()["pending"]:
                break
            time.sleep(0.01)
        p = self.h.pairing_state()["pending"]
        self.assertEqual({k: p[k] for k in ("name", "model", "ip", "app")}, {"name": "Кабинет 605", "model": "Maxon", "ip": IP, "app": "1.0"})
        self.assertNotIn("mk", p)
        self.h.approve(p["pair_id"])
        th.join(5)
        self.assertEqual(out["r"]["status"], "ok")
        self.assertFalse(self.h.approve(p["pair_id"]))  # повторное решение - нет

    def test_code_reuse_and_expiry(self):
        self.h.open_pairing()
        code = self.h.win["code"]
        self.begin()
        with self.assertRaises(Deny):  # код использован
            self.h.pair_begin({"dev_id": "dev9", "A": "2"}, IP)
        self.h.open_pairing()
        self.clock.t += 301
        with self.assertRaises(Deny) as c:
            self.h.pair_begin({"dev_id": "dev9", "A": "2"}, IP)
        self.assertEqual(c.exception.text, "pairing off")
        self.assertFalse(self.h.pairing_state()["open"])

    def test_five_wrong_closes_window(self):
        self.h.open_pairing()
        code = self.h.win["code"]
        wrong = "000000" if code != "000000" else "111111"
        host.PAIR_BEGINS = 99  # здесь проверяем счётчик неверных кодов, а не лимит begin
        self.addCleanup(setattr, host, "PAIR_BEGINS", 3)
        for i in range(5):
            r, _ = self.begin(code=wrong, dev_id=f"d{i}")
            self.assertIsInstance(r, Deny)
            self.assertEqual((r.code, r.text), (403, "bad code"))
        self.assertFalse(self.h.pairing_state()["open"])
        with self.assertRaises(Deny):  # верный код после этого уже не поможет
            self.begin(code=code, dev_id="dz")
        self.assertEqual(self.h.devices(), [])

    def test_begin_limit_per_window(self):
        self.h.open_pairing()
        for i in range(3):
            self.h.pair_begin({"dev_id": f"d{i}", "A": host.dh_keypair()[1]}, IP)
        with self.assertRaises(Deny) as c:
            self.h.pair_begin({"dev_id": "d9", "A": host.dh_keypair()[1]}, IP)
        self.assertEqual((c.exception.code, c.exception.text), (403, "pairing busy"))
        self.h.pair_begin({"dev_id": "d8", "A": host.dh_keypair()[1]}, "10.0.0.9")  # другой IP не задет (N1)
        self.h.open_pairing()  # новое окно - новый счёт
        self.h.pair_begin({"dev_id": "d9", "A": host.dh_keypair()[1]}, IP)

    def test_begin_global_cap_per_window(self):
        self.h.open_pairing()
        for i in range(host.PAIR_BEGINS_ALL):
            self.h.sessions.clear()  # лимит 8 живых сеансов здесь не при чём
            self.h.pair_begin({"dev_id": f"d{i}", "A": host.dh_keypair()[1]}, f"10.0.1.{i}")
        with self.assertRaises(Deny) as c:
            self.h.pair_begin({"dev_id": "dz", "A": host.dh_keypair()[1]}, "10.0.2.1")
        self.assertEqual((c.exception.code, c.exception.text), (403, "pairing busy"))

    def test_wrong_then_right_within_limit(self):
        self.h.open_pairing()
        code = self.h.win["code"]
        r, _ = self.begin(code="000000" if code != "000000" else "111111")
        self.assertIsInstance(r, Deny)
        self.assertEqual(len(self.begin()[0]), 64)

    def test_user_deny_and_timeout(self):
        self.h.open_pairing()
        r, _ = self.begin(approve=False)
        self.assertEqual(r, {"status": "denied"})
        self.assertEqual(self.h.devices(), [])
        self.h.open_pairing()
        self.h.pair_wait = 0.2
        r, _ = self.begin(approve=None)
        self.assertEqual(r, {"status": "timeout"})
        self.assertEqual(self.h.devices(), [])
        self.assertFalse(self.h.pairing_state()["open"])

    def test_bad_input(self):
        self.h.open_pairing()
        for body in ({"dev_id": "../x", "A": "2"}, {"dev_id": "d" * 33, "A": "2"}, {"dev_id": "d", "A": "1"},
                     {"dev_id": "d", "A": "0A"}, {"dev_id": "d", "A": format(host.DH_P - 1, "x")}, {"dev_id": "d"}):
            with self.assertRaises(Deny) as c:
                self.h.pair_begin(body, IP)
            self.assertEqual(c.exception.code, 400)
        with self.assertRaises(Deny):  # finish без begin / чужой IP
            self.h.pair_finish({"pair_id": "0" * 16, "proof": "0" * 64}, IP)
        x, A = host.dh_keypair()
        b = self.h.pair_begin({"dev_id": "d", "A": A}, IP)
        with self.assertRaises(Deny):
            self.h.pair_finish({"pair_id": b["pair_id"], "proof": "0" * 64}, "10.9.9.9")
        with self.assertRaises(Deny):
            self.h.pair_finish({"pair_id": b["pair_id"], "proof": "я" * 64}, IP)

    def test_blocked_cannot_repair_and_repair_replaces_key(self):
        self.h.open_pairing()
        k1, _ = self.begin()
        self.h.block("dev1", True)
        self.h.open_pairing()
        with self.assertRaises(Deny) as c:
            self.begin()
        self.assertEqual(c.exception.text, "blocked")
        self.h.block("dev1", False)
        self.h.set_perms("dev1", ["view", "control"])
        k2, _ = self.begin()
        self.assertNotEqual(k1, k2)
        with self.assertRaises(Deny):  # старый ключ мёртв
            self.h.check("/stream", req("dev1", k1, "/stream"), IP)
        # повторная привязка не наследует права (в т.ч. control)
        self.assertEqual(self.h.check("/stream", req("dev1", k2, "/stream"), IP)["perms"], list(host.DEFAULT_PERMS))

    def pend(self, **kw):
        out, th = board_pair(self.h, finish=False, **kw)
        for _ in range(200):
            if self.h.pairing_state()["pending"]:
                break
            time.sleep(0.01)
        return self.h.pairing_state()["pending"], out, th

    def test_repair_replaces_and_keeps_block(self):
        self.h.open_pairing()
        p, out, th = self.pend()
        self.assertIsNone(p["replaces"])
        self.h.approve(p["pair_id"])
        th.join(5)
        self.h.rename("dev1", "Актовый зал")
        self.h.set_perms("dev1", ["view", "control"])
        self.h.devs["dev1"]["last_ip"] = "10.0.0.77"
        self.h.open_pairing()
        p, out, th = self.pend()
        self.assertEqual(p["replaces"], {"name": "Актовый зал", "ip": "10.0.0.77"})
        self.h.block("dev1", True)  # заблокировали, пока шёл запрос: привязка блок не снимает
        self.h.approve(p["pair_id"])
        th.join(5)
        d = self.h.devs["dev1"]
        self.assertEqual((d["blocked"], d["perms"], d["name"]), (True, list(host.DEFAULT_PERMS), "Актовый зал"))

    def test_sas(self):
        self.h.open_pairing()
        x, A = host.dh_keypair()
        b = self.h.pair_begin({"dev_id": "dev1", "name": "n", "model": "m", "app": "1", "A": A}, IP)
        S = host.dh_secret(x, b["B"])
        T = f"caspian-pair-v1|{b['pair_id']}|{b['nh']}|{A}|{b['B']}"
        mk = hmac.new(S, f"mk|{self.h.win['code']}|{T}".encode(), hashlib.sha256).digest()
        th = threading.Thread(target=lambda: self.h.pair_finish(
            {"pair_id": b["pair_id"], "proof": hmac.new(mk, f"board|{T}".encode(), hashlib.sha256).hexdigest()}, IP))
        th.start()
        for _ in range(200):
            if self.h.pairing_state()["pending"]:
                break
            time.sleep(0.01)
        want = f"{int.from_bytes(hmac.new(mk, b'sas|' + T.encode(), hashlib.sha256).digest()[:4], 'big') % 10000:04d}"
        p = self.h.pairing_state()["pending"]
        self.assertEqual(p["sas"], want)
        self.assertRegex(p["sas"], r"\d{4}")
        self.assertNotIn(self.h.win["code"], json.dumps(p))
        self.h.deny(p["pair_id"])
        th.join(5)

    def test_temp_control_survives_restart_safely(self):
        d = tempfile.mkdtemp(dir=ROOT)
        h = new_host(d=d)
        paired(h)
        self.assertTrue(h.grant_temp_control("dev1"))
        self.assertIn("control", h.devs["dev1"]["perms"])
        h2 = new_host(d=d)  # «перезапуск ПК»: трансляции нет
        self.assertNotIn("control", h2.devs["dev1"]["perms"])
        self.assertNotIn("temp_control", h2.devs["dev1"])
        with open(os.path.join(d, "devices.json"), encoding="utf-8") as f:
            self.assertNotIn("control", json.load(f)["dev1"]["perms"])

    def test_temp_control_sweep_and_manual(self):
        h = new_host()
        paired(h)
        paired(h, "dev2", "Кабинет 7")
        h.grant_temp_control("dev1"), h.grant_temp_control("dev2")
        h.temp_keep = lambda: {"dev1"}  # dev1 транслируется
        h.sweep()
        self.assertEqual(["control" in h.devs[d]["perms"] for d in ("dev1", "dev2")], [True, False])
        h.set_perms("dev1", list(host.DEFAULT_PERMS) + ["control"])  # админ включил вручную
        self.assertNotIn("temp_control", h.devs["dev1"])
        h.temp_keep = lambda: ()
        h.sweep()
        self.assertIn("control", h.devs["dev1"]["perms"])  # ручное право sweep не трогает
        # закрытие открытого сеанса управления при снятии
        h.grant_temp_control("dev2")
        h.register("dev2", "control", lambda: closed.append(1))
        closed = []
        h.sweep()
        self.assertEqual(closed, [1])

    def test_temp(self):
        self.h.open_pairing(temp_hours=2)
        k, _ = self.begin()
        d = self.h.devices()[0]
        self.assertEqual((d["perms"], d["temp"], d["expires"]), (["view", "audio"], True, self.clock.t + 7200))


class Connections(unittest.TestCase):
    def setUp(self):
        self.clock = Clock()
        self.h = new_host(self.clock)
        self.key = paired(self.h)
        self.h.set_perms("dev1", ["view", "audio", "control"])
        self.closed = []

    def conn(self, need="view", dev="dev1"):
        return self.h.register(dev, need, lambda: self.closed.append(need))

    def test_revoke_closes(self):
        self.conn(), self.conn("control")
        self.assertTrue(self.h.devices()[0]["online"])
        self.h.remove("dev1")
        self.assertEqual(sorted(self.closed), ["control", "view"])
        with self.assertRaises(Deny):
            self.conn()

    def test_block_kick(self):
        self.conn()
        self.h.block("dev1")
        self.assertEqual(self.closed, ["view"])
        with self.assertRaises(Deny):
            self.conn()
        self.h.block("dev1", False)
        self.conn()
        self.assertEqual(self.h.kick("dev1"), 1)

    def test_perm_change_closes_only_affected(self):
        self.conn(), self.conn("control")
        self.h.set_perms("dev1", ["view", "audio"])
        self.assertEqual(self.closed, ["control"])
        self.h.set_perms("dev1", ["audio"])
        self.assertEqual(self.closed, ["control", "view"])

    def test_expiry_sweep(self):
        self.h.devs["dev1"]["expires"] = self.clock.t + 5
        self.conn()
        self.h.sweep()
        self.assertEqual(self.closed, [])
        self.clock.t += 6
        self.h.sweep()
        self.assertEqual(self.closed, ["view"])

    def test_control_single_and_heartbeat(self):
        self.h.open_pairing()
        board_pair(self.h, "dev2", "Вторая")
        self.h.set_perms("dev2", ["view", "control"])
        ended = []
        self.h.ctl_begin("dev1", "s1", ended.append)
        self.assertFalse(self.h.control_free())
        self.assertEqual(self.h.control_state()["name"], "Кабинет 605")
        with self.assertRaises(Deny) as c:
            self.h.ctl_begin("dev2", "s2", ended.append)
        self.assertEqual((c.exception.code, c.exception.text), (409, "busy"))
        self.assertFalse(self.h.ctl_touch("dev1", "other"))
        self.assertTrue(self.h.ctl_touch("dev1", "s1"))
        self.clock.t += 4
        self.h.sweep()
        self.assertEqual(ended, [])
        self.assertTrue(self.h.ctl_touch("dev1", "s1"))
        self.clock.t += 6  # нет hb > 5 с
        self.h.sweep()
        self.assertEqual(len(ended), 1)
        self.assertTrue(self.h.control_free())
        self.assertFalse(self.h.ctl_touch("dev1", "s1"))
        self.h.ctl_begin("dev2", "s2", ended.append)  # теперь свободно
        self.h.set_perms("dev2", ["view"])  # отзыв права control закрывает сеанс
        self.assertEqual(len(ended), 2)
        self.assertTrue(self.h.control_free())
        self.h.ctl_begin("dev1", "s3", ended.append)
        self.assertTrue(self.h.stop_control())
        self.assertEqual(len(ended), 3)

    def test_throttle(self):
        for _ in range(150):
            self.h.throttle("dev1")
        with self.assertRaises(Deny):
            self.h.throttle("dev1")
        self.clock.t += 1
        self.h.throttle("dev1")


class Files(unittest.TestCase):
    def test_clean_name(self):
        c = host.clean_name
        self.assertEqual(c("../../evil.txt"), "evil.txt")
        self.assertEqual(c("..\\..\\evil.txt"), "evil.txt")
        self.assertEqual(c("C:\\Windows\\system32\\a.dll"), "a.dll")
        self.assertEqual(c("C:a.txt"), "C_a.txt")
        self.assertEqual(c("CON"), "_CON")
        self.assertEqual(c("nul.txt"), "_nul.txt")
        self.assertEqual(c("COM1.tar.gz"), "_COM1.tar.gz")
        self.assertEqual(c('a<b>c"d|e?f*.txt'), "a_b_c_d_e_f_.txt")
        self.assertEqual(c("file.txt. . "), "file.txt")
        self.assertEqual(c("a.txt:stream"), "a.txt_stream")
        self.assertEqual(c("Привет мир.docx"), "Привет мир.docx")
        self.assertLessEqual(len(c("x" * 500 + ".pdf")), 120)
        # L6: bidi и управляющие символы, надстрочные цифры, CONIN$/CONOUT$/CLOCK$
        self.assertEqual(c("doc\u202etxt.exe"), "doctxt.exe")
        self.assertEqual(c("a\u2066b\u2069\u200e\u200fc.txt"), "abc.txt")
        self.assertEqual(c("a\x07b\x7f\x85c"), "a_b__c")
        self.assertEqual(c("COM\u00b9"), "_COM\u00b9")
        self.assertEqual(c("lpt\u00b2.txt"), "_lpt\u00b2.txt")
        self.assertEqual(c("CON\u202e.txt"), "_CON.txt")
        for n in ("CONIN$", "conout$", "CLOCK$.log", "\uff23\uff2f\uff2e"):
            self.assertTrue(c(n).startswith("_"), n)
        self.assertEqual(c("CONSOLE.txt"), "CONSOLE.txt")
        for bad in ("", "..", "...", "/", "a/", " . "):
            with self.assertRaises(ValueError):
                c(bad)

    def put(self, data, name="a.txt", sha=None, size=None, folder=None):
        folder = folder or tempfile.mkdtemp(dir=ROOT)
        sha = sha or hashlib.sha256(data).hexdigest()
        return host.receive(io.BytesIO(data), len(data) if size is None else size, sha, name, folder), folder

    def test_receive(self):
        n, f = self.put(b"hello")
        self.assertEqual(open(os.path.join(f, n), "rb").read(), b"hello")
        n2, _ = self.put(b"world", folder=f)
        n3, _ = self.put(b"!", folder=f)
        self.assertEqual((n, n2, n3), ("a.txt", "a (2).txt", "a (3).txt"))
        self.assertEqual(sorted(os.listdir(f)), ["a (2).txt", "a (3).txt", "a.txt"])  # .part не остаётся

    def test_bad_inputs(self):
        for kw, code in ((dict(sha="0" * 64), 422), (dict(sha="zz"), 400), (dict(sha="0" * 63), 400),
                         (dict(size=10), 400)):  # короче заявленного
            f = tempfile.mkdtemp(dir=ROOT)
            with self.assertRaises(Deny) as c:
                self.put(b"hello", folder=f, **kw)
            self.assertEqual(c.exception.code, code)
            self.assertEqual(os.listdir(f), [])
        with self.assertRaises(Deny) as c:
            host.receive(io.BytesIO(b""), host.MAX_FILE + 1, "0" * 64, "a", tempfile.mkdtemp(dir=ROOT))
        self.assertEqual(c.exception.code, 413)
        with self.assertRaises(Deny) as c:
            host.receive(io.BytesIO(b""), -1, "0" * 64, "a", tempfile.mkdtemp(dir=ROOT))
        self.assertEqual(c.exception.code, 413)
        real = shutil.disk_usage
        shutil.disk_usage = lambda p: shutil._ntuple_diskusage(100, 100, 0)
        try:
            with self.assertRaises(Deny) as c:
                self.put(b"x")
            self.assertEqual(c.exception.code, 507)
        finally:
            shutil.disk_usage = real

    def test_reserved_space_shared(self):
        real = shutil.disk_usage
        shutil.disk_usage = lambda p: shutil._ntuple_diskusage(10 << 30, 0, host.MIN_FREE + 100)
        try:
            host._reserved = 90  # идущая параллельная загрузка уже заняла 90 байт из 100 свободных
            with self.assertRaises(Deny) as c:
                self.put(b"x" * 20)
            self.assertEqual(c.exception.code, 507)
            self.assertEqual(host._reserved, 90)
            host._reserved = 0
            self.put(b"x" * 20)
            self.assertEqual(host._reserved, 0)  # после приёма (и после ошибки) резерв снят
            with self.assertRaises(Deny):
                self.put(b"x", sha="0" * 64)
            self.assertEqual(host._reserved, 0)
        finally:
            shutil.disk_usage = real
            host._reserved = 0

    def test_clean_parts(self):
        root = tempfile.mkdtemp(dir=ROOT)
        sub = os.path.join(root, "Каб")
        os.makedirs(sub)
        old, new, keep = (os.path.join(sub, n) for n in (".a.part", ".b.part", "x.txt"))
        for f in (old, new, keep):
            open(f, "w").close()
        past = time.time() - 2 * 86400
        os.utime(old, (past, past))
        os.utime(keep, (past, past))
        self.assertEqual(host.clean_parts(root), 1)
        self.assertEqual(sorted(os.listdir(sub)), [".b.part", "x.txt"])
        self.assertEqual(host.clean_parts(os.path.join(root, "нет")), 0)

    def test_put_file_paths(self):
        h = new_host()
        dev = {"dev_id": "dev1", "name": "Каб:605"}
        data = b"x" * 10
        q = {"name": "..\\..\\CON", "size": "10", "sha": hashlib.sha256(data).hexdigest()}
        name = h.put_file(dev, io.BytesIO(data), q)
        self.assertEqual(name, "_CON")
        folder = host.receive_dir(host.clean_name(dev["name"]))
        self.assertTrue(os.path.isfile(os.path.join(folder, "_CON")))
        self.assertTrue(os.path.realpath(folder).startswith(os.path.realpath(os.environ["USERPROFILE"])))
        n2 = h.put_file({"dev_id": "dev7", "name": ".."}, io.BytesIO(data), q)  # имя доски негодно для папки - папка по dev_id
        self.assertTrue(os.path.isfile(os.path.join(host.receive_dir("dev7"), n2)))
        for bad in ({"name": "", "size": "1", "sha": "0" * 64}, {"name": "a", "size": "x", "sha": "0" * 64}):
            with self.assertRaises(Deny):
                h.put_file(dev, io.BytesIO(b"x"), bad)


class TS(unittest.TestCase):
    @staticmethod
    def pkt(pid, payload=b"", pusi=False):
        return (bytes([0x47, (0x40 if pusi else 0) | pid >> 8, pid & 255, 0x10]) + payload).ljust(188, b"\xff")

    def pmt(self, streams):
        es = b"".join(bytes([t, 0xE0 | p >> 8, p & 255, 0xF0, 0]) for t, p in streams)
        body = bytes([0, 1, 0xC1, 0, 0, 0xE1, 0, 0xF0, 0]) + es + bytes(4)  # program 1, PCR 0x100, CRC не проверяется
        sec = bytes([2, 0xB0 | len(body) >> 8, len(body) & 255]) + body
        return self.pkt(0x1000, b"\0" + sec, True)

    def test_audio_pids(self):
        self.assertEqual(host.ts_audio_pids(self.pmt([(0x1B, 0x100), (0x0F, 0x101)])), {0x101})
        self.assertEqual(host.ts_audio_pids(self.pmt([(0x0F, 0x200), (0x1B, 0x100), (0x04, 0x201)])), {0x200, 0x201})
        self.assertEqual(host.ts_audio_pids(self.pmt([(0x1B, 0x100)])), set())
        self.assertEqual(host.ts_audio_pids(b"\x47" + b"\xff" * 187), set())
        self.assertEqual(host.ts_audio_pids(b"junk"), set())

    def test_strip(self):
        data = self.pkt(0x100) + self.pkt(0x101) + self.pkt(0x1000) + self.pkt(0x101)
        self.assertEqual(host.ts_strip(data, {0x101}), self.pkt(0x100) + self.pkt(0x1000))
        self.assertEqual(host.ts_strip(data, set()), data)


# ---------- HTTP: настоящий server.H на свободном порту ----------

class Http(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        import server  # поднимает всё, кроме ffmpeg/трея
        cls.server = server

        class Ctl:  # вместо inputctl: пишет, что с ним делали
            made = []

            def __init__(s):
                s.calls, s.closed = [], 0
                Ctl.made.append(s)

            def open(s, rect):
                s.rect = rect

            def apply(s, ev):
                s.calls.append(ev)
                return len(ev)

            def close(s):
                s.closed += 1

        cls.Ctl = Ctl
        server.inputctl = type("M", (), {"Controller": Ctl})
        server.start_encoder = server.stop_encoder = lambda: None
        cls.h = server.HOST = Host(dir=tempfile.mkdtemp(dir=ROOT), name=lambda: "ПК учителя")
        cls.httpd = server.Srv(("127.0.0.1", 0), server.H)
        cls.port = cls.httpd.server_address[1]
        cls.addr = f"127.0.0.1:{cls.port}"  # параметр a: куда доска отправила запрос
        threading.Thread(target=cls.httpd.serve_forever, daemon=True).start()
        cls.h.open_pairing()
        cls.key = cls.pair("dev1", "Каб 1")

    @classmethod
    def tearDownClass(cls):
        cls.httpd.shutdown()

    @classmethod
    def pair(cls, dev_id, name):
        cls.h.open_pairing()
        x, A = host.dh_keypair()
        b = cls.call("POST", "/pair/begin", body=json.dumps({"dev_id": dev_id, "name": name, "model": "m", "app": "1", "A": A}).encode())[1]
        b = json.loads(b)
        S = host.dh_secret(x, b["B"])
        T = host.pair_T(b["pair_id"], b["nh"], A, b["B"])
        mk = host.pair_mk(S, cls.h.win["code"], T)
        res = {}
        th = threading.Thread(target=lambda: res.update(r=cls.call("POST", "/pair/finish", body=json.dumps(
            {"pair_id": b["pair_id"], "proof": host.pair_proof(mk, T)}).encode())))
        th.start()
        while not cls.h.pairing_state()["pending"]:
            time.sleep(0.01)
        cls.h.approve(b["pair_id"])
        th.join(5)
        r = json.loads(res["r"][1])
        wrap = host._mac(mk, "wrap|" + T)
        return bytes(a ^ c for a, c in zip(bytes.fromhex(r["ct"]), wrap)).hex()

    @classmethod
    def call(cls, method, path, params=None, body=None, key=None, dev="dev1", sign_body=True, headers=None):
        p = dict(params or {})
        if key:
            if body is not None and sign_body:
                p["bh"] = hashlib.sha256(body).hexdigest()
            p = req(dev, key, path.split("?")[0], {"a": cls.addr} | p)
        c = http.client.HTTPConnection("127.0.0.1", cls.port, timeout=10)
        c.request(method, path + ("?" + urlencode(p, quote_via=quote) if p else ""), body=body, headers=headers or {})
        r = c.getresponse()
        return r.status, r.read()

    def test_anonymous_and_info(self):
        self.assertEqual(self.call("GET", "/stream")[0], 403)
        self.assertEqual(self.call("GET", "/")[0], 403)
        self.assertEqual(self.call("GET", "/stream", {"d": "dev1", "n": "1", "s": "0" * 64})[0], 403)
        self.assertEqual(self.call("GET", "/stream")[1], b"unknown device")
        self.assertEqual(self.call("POST", "/pair/begin", body=b"{}")[0], 403)  # окно закрыто (использовано)
        self.assertEqual(self.call("GET", "/host/info", key=self.key), (400, b"bad c"))  # без c нельзя
        self.assertEqual(self.call("GET", "/host/info", {"c": "zz"}, key=self.key), (400, b"bad c"))
        c = "ab" * 16
        st, body = self.call("GET", "/host/info", {"c": c}, key=self.key)
        info = json.loads(body)
        self.assertEqual(info["x"], hmac.new(self.key.encode(), f"host|{c}|{self.addr}".encode(), hashlib.sha256).hexdigest())
        self.assertEqual((st, info["proto"], info["host_id"], info["name"]), (200, 1, self.h.host_id, self.server.get_name()))
        self.assertEqual(info["perms"], list(host.DEFAULT_PERMS))
        self.assertIn("control", info["features"])
        self.assertEqual(self.call("GET", "/nothing", key=self.key)[0], 404)

    def test_bad_addr_http(self):
        for a in ("127.0.0.1:1", "127.0.0.1", "8.8.8.8:" + str(self.port)):
            p = req("dev1", self.key, "/host/info", {"a": a})
            c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
            c.request("GET", "/host/info?" + urlencode(p, quote_via=quote))
            r = c.getresponse()
            self.assertEqual((r.status, r.read()), (403, b"bad addr"))
        p = req("dev1", self.key, "/host/info")  # без a
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
        c.request("GET", "/host/info?" + urlencode(p, quote_via=quote))
        self.assertEqual(c.getresponse().read(), b"bad addr")
        self.h.banned.clear(), self.h.fails.clear()

    def setUp(self):
        self.h.banned.clear(), self.h.fails.clear()  # неудачи прошлых тестов с того же 127.0.0.1 не должны банить следующие

    def raw(self, head):
        s = socket.create_connection(("127.0.0.1", self.port), timeout=5)
        s.sendall(head)
        return s

    def test_dos_idle_and_slow_connections_time_out(self):
        srv, old = self.server, self.server.H.timeout
        srv.H.timeout = 0.5
        try:
            idle = [socket.create_connection(("127.0.0.1", self.port)) for _ in range(5)]
            idle.append(self.raw(b"GET /stre"))  # недописанный запрос
            p = req("dev1", self.key, "/ctl/events", {"bh": "0" * 64, "a": self.addr})  # подпись верна, а тело не приходит
            idle.append(self.raw(("POST /ctl/events?" + urlencode(p, quote_via=quote) + " HTTP/1.0\r\nContent-Length: 100\r\n\r\n").encode()))
            t0 = time.time()
            for s in idle:
                s.settimeout(5), self.addCleanup(s.close)
                try:
                    self.assertEqual(s.recv(100), b"")  # закрыто сервером без ответа
                except ConnectionError:
                    pass
            self.assertLess(time.time() - t0, 3)
            for _ in range(100):
                if not self.httpd.per_ip:
                    break
                time.sleep(0.05)
            self.assertEqual(self.httpd.per_ip, {})  # потоки освободились
        finally:
            srv.H.timeout = old

    def test_dos_no_body_read_before_auth(self):
        # неподписанный запрос с обещанным, но не присланным телом отвечает сразу, не дожидаясь тела
        for path, extra in (("/ctl/events", b""), ("/files/put?name=a&size=100000&sha=" + "0" * 64, b""), ("/pair/begin", b"")):
            s = self.raw(f"POST {path} HTTP/1.0\r\nContent-Length: {100000 if 'files' in path else 8000}\r\n\r\n".encode())
            t0 = time.time()
            self.assertIn(b" 403 ", s.recv(200))
            self.assertLess(time.time() - t0, 2)
            s.close()
        s = self.raw(b"POST /ctl/events HTTP/1.0\r\nContent-Length: 70000\r\n\r\n")  # предел до проверки подписи
        self.assertIn(b" 413 ", s.recv(200))
        s.close()
        s = self.raw(f"POST /files/put HTTP/1.0\r\nContent-Length: {host.MAX_FILE + 1}\r\n\r\n".encode())
        self.assertIn(b" 413 ", s.recv(200))
        s.close()

    def test_dos_per_ip_limit(self):
        srv, old = self.server, self.server.H.timeout
        srv.H.timeout = 3
        try:
            held = [socket.create_connection(("127.0.0.1", self.port)) for _ in range(srv.MAX_CONN_IP)]
            for _ in range(100):  # сервер принимает соединения по очереди
                if self.httpd.per_ip.get("127.0.0.1") == srv.MAX_CONN_IP:
                    break
                time.sleep(0.02)
            extra = socket.create_connection(("127.0.0.1", self.port), timeout=5)  # без запроса: иначе RST съест ответ
            self.assertIn(b" 429 ", extra.recv(200))
            extra.close()
            for s in held:
                s.close()
            for _ in range(100):
                if not self.httpd.per_ip:
                    break
                time.sleep(0.05)
            self.assertEqual(self.call("GET", "/stream")[0], 403)  # после освобождения слоты снова есть
        finally:
            srv.H.timeout = old

    def test_replay(self):
        p = req("dev1", self.key, "/host/info", {"a": self.addr, "c": "cd" * 16})
        for want in (200, 403):
            c = http.client.HTTPConnection("127.0.0.1", self.port)
            c.request("GET", "/host/info?" + urlencode(p, quote_via=quote))
            self.assertEqual(c.getresponse().status, want)

    def test_stream_audio_and_revoke(self):
        srv = self.server
        h = self.h
        h.set_perms("dev1", ["view"])
        ts = TS()
        video, audio = ts.pkt(0x100), ts.pkt(0x101)
        srv.audio_pids.clear()
        srv.audio_pids.add(0x101)
        p = req("dev1", self.key, "/stream", {"a": self.addr})
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
        c.request("GET", "/stream?" + urlencode(p, quote_via=quote))
        r = c.getresponse()
        self.assertEqual(r.status, 200)
        for _ in range(200):
            if srv.clients:
                break
            time.sleep(0.01)
        (v,) = list(srv.clients)
        v.skip = False
        srv.push(v, video + audio + video)
        self.assertEqual(r.read(376), video + video)  # звук без права audio не отдаётся
        h.set_perms("dev1", ["view", "audio"])
        srv.push(v, audio + video)
        self.assertEqual(r.read(376), audio + video)
        h.set_perms("dev1", ["view"])
        h.set_perms("dev1", [])  # потеря права view обрывает поток
        self.assertEqual(r.read(), b"")
        c.close()
        h.set_perms("dev1", list(host.DEFAULT_PERMS))

    def test_stream_revoke_closes(self):
        srv, h = self.server, self.h
        h.set_perms("dev1", list(host.DEFAULT_PERMS))
        p = req("dev1", self.key, "/stream", {"a": self.addr})
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
        c.request("GET", "/stream?" + urlencode(p, quote_via=quote))
        r = c.getresponse()
        for _ in range(200):
            if srv.clients:
                break
            time.sleep(0.01)
        t0 = time.time()
        h.block("dev1", True)
        self.assertEqual(r.read(), b"")
        self.assertLess(time.time() - t0, 2)
        h.block("dev1", False)

    def test_files(self):
        data = b"data" * 100
        sha = hashlib.sha256(data).hexdigest()
        q = {"name": "../x/CON", "size": str(len(data)), "sha": sha}
        st, body = self.call("POST", "/files/put", q, data, self.key, sign_body=False)
        self.assertEqual((st, json.loads(body)["name"]), (200, "_CON"))
        folder = os.path.join(os.environ["USERPROFILE"], "CaspianShare", "Received", "Каб 1")
        self.assertEqual(open(os.path.join(folder, "_CON"), "rb").read(), data)
        st, _ = self.call("POST", "/files/put", q | {"sha": "0" * 64}, data, self.key, sign_body=False)
        self.assertEqual(st, 422)
        st, _ = self.call("POST", "/files/put", q | {"size": "5"}, data, self.key, sign_body=False)  # Content-Length != size
        self.assertEqual(st, 400)
        st, _ = self.call("POST", "/files/put", q | {"size": str(5 << 30)}, data, self.key, sign_body=False)
        self.assertEqual(st, 400)
        self.assertEqual(self.call("POST", "/files/put", q, data)[0], 403)  # без подписи
        self.h.set_perms("dev1", ["view"])
        self.assertEqual(self.call("POST", "/files/put", q, data, self.key, sign_body=False)[1], b"no permission: files_put")
        self.h.set_perms("dev1", list(host.DEFAULT_PERMS))
        self.assertFalse([n for n in os.listdir(folder) if n.endswith(".part")])

    def test_control(self):
        h, srv = self.h, self.server
        ev = json.dumps({"session": "s1", "events": [{"t": "hb"}, {"t": "move", "x": .5, "y": .5}]}).encode()
        opn = json.dumps({"session": "s1", "mode": "monitor"}).encode()
        self.assertEqual(self.call("POST", "/ctl/open", body=opn, key=self.key)[1], b"no permission: control")
        h.set_perms("dev1", ["view", "control"])
        st, body = self.call("POST", "/ctl/open", body=opn, key=self.key)
        self.assertEqual((st, json.loads(body)["ok"]), (200, True))
        ctl = srv.ctl_dev
        self.assertEqual(set(ctl.rect), {"x", "y", "w", "h"})
        self.assertEqual(json.loads(self.call("POST", "/ctl/events", body=ev, key=self.key)[1]), {"ok": True, "applied": 2})
        # подмена тела: подпись на одно, отправлено другое
        c = http.client.HTTPConnection("127.0.0.1", self.port)
        p = req("dev1", self.key, "/ctl/events", {"bh": hashlib.sha256(ev).hexdigest(), "a": self.addr})
        c.request("POST", "/ctl/events?" + urlencode(p, quote_via=quote), body=ev.replace(b"0.5", b"0.9"))
        self.assertEqual(c.getresponse().status, 403)
        self.assertEqual(len(ctl.calls), 1)
        # второй управляющий - busy
        self.key2 = self.pair("dev2", "Каб 2")
        h.set_perms("dev2", ["view", "control"])
        self.assertEqual(self.call("POST", "/ctl/open", body=opn, key=self.key2, dev="dev2")[1], b"busy")
        bad = json.dumps({"session": "zzz", "events": []}).encode()
        self.assertEqual(self.call("POST", "/ctl/events", body=bad, key=self.key)[0], 409)
        # нет hb больше таймаута - сеанс закрыт и всё отпущено
        host_closed = ctl.closed
        old = host.CTL_TIMEOUT
        host.CTL_TIMEOUT = 0.2
        time.sleep(0.4)
        h.sweep()
        host.CTL_TIMEOUT = old
        self.assertEqual(ctl.closed, host_closed + 1)
        self.assertEqual(self.call("POST", "/ctl/events", body=ev, key=self.key)[0], 409)
        # отзыв права control закрывает сеанс
        self.assertEqual(self.call("POST", "/ctl/open", body=opn, key=self.key)[0], 200)
        h.set_perms("dev1", ["view"])
        self.assertEqual(ctl.closed, host_closed + 2)
        self.assertTrue(h.control_free())
        h.set_perms("dev1", list(host.DEFAULT_PERMS))

    def test_discovery(self):
        u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        u.bind(("127.0.0.1", 0))
        threading.Thread(target=self.server.announce, args=(u, 8765), daemon=True).start()
        c = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        c.settimeout(3)
        c.sendto(b"SCREENCAST2?", u.getsockname())
        self.assertEqual(c.recvfrom(200)[0].decode(), f"CSHOST2:8765:{self.h.host_id}::{self.server.get_name()}")
        self.h.open_pairing()
        c.sendto(b"SCREENCAST2?", u.getsockname())
        self.assertEqual(c.recvfrom(200)[0].decode(), f"CSHOST2:8765:{self.h.host_id}:p:{self.server.get_name()}")
        self.h.close_pairing()
        c.sendto(b"SCREENCAST?", u.getsockname())
        self.assertTrue(c.recvfrom(200)[0].startswith(b"SCREENCAST:8765:"))


if __name__ == "__main__":
    try:
        unittest.main(verbosity=1, exit=False)
    finally:
        shutil.rmtree(ROOT, ignore_errors=True)
