"""Host-сторона защищённой модели привязок (docs/PROTOCOL.md). Чистая логика: без server.py, ffmpeg и окна.

Все права проверяет ПК. Доска без привязки не получает ничего: ни картинки, ни звука, ни управления, ни файлов.
Данные - в %APPDATA%\\CaspianScreen: host.json (host_id), devices.json (привязки с ключами K; атомарная запись).
Ключи и код сопряжения в журнал не пишутся никогда.

API для окна программы (всё потокобезопасно; объект Host создаёт server.py, окно берёт его как admin.host):
    open_pairing(temp_hours=None) -> {"code", "expires"}   открыть окно сопряжения (код 6 цифр, 5 минут, 1 использование)
    close_pairing()
    pairing_state() -> {"open", "code", "expires", "pending": {"pair_id","name","model","ip","app","sas","replaces"} | None}
    approve(pair_id) -> bool       "Привязать" (False - запрос уже снят: таймаут/отказ); повторная привязка сбрасывает права
    deny(pair_id) -> bool          "Отклонить"
    devices() -> [dict]            привязанные: dev_id, name, room, model, app, perms, blocked, created, last_seen,
                                   last_ip, expires, temp, online. Ключей нет.
    set_perms(dev_id, perms)       права из PERMS; потерянные права немедленно закрывают соединения
    rename(dev_id, name, room="")
    block(dev_id, on=True)         блок закрывает соединения; заблокированная доска не может и заново привязаться
    remove(dev_id)                 отзыв: запись и ключ удаляются, соединения закрываются
    kick(dev_id)                   закрыть соединения, не трогая привязку
    control_state() -> {"dev_id","name","since"} | None    кто сейчас управляет ПК
    stop_control()                 кнопка «Прекратить»
    outbound(dev_id, path, params) подписанные параметры запроса Host -> доска (/h/*, PROTOCOL §8); ключ наружу не уходит
    board_get(ip, port, signed, path) / board_put(...)   сами запросы к агенту доски; ответ (код, текст), сбои -> BoardError
Журнал: Host(log=f), f(kind, text); kind: pair, device, control, files, security, auth."""
import hashlib, hmac, http.client, ipaddress, itertools, json, os, re, secrets, shutil, socket, subprocess, threading, time, unicodedata
from collections import deque
from urllib.parse import quote, unquote, urlencode

PROTO = 1
PERMS = ("view", "audio", "control", "files_get", "files_put", "clipboard", "autoconnect", "reverse")
DEFAULT_PERMS = ("view", "audio", "files_get", "files_put", "autoconnect")  # control - только по явному включению
TEMP_PERMS = ("view", "audio")
WINDOW = 120_000_000  # мкс: окно Sign.Guard
PAIR_TTL, PAIR_WAIT, PAIR_TRIES, PAIR_BEGINS, PAIR_BEGINS_ALL = 300, 90, 5, 3, 10  # begin за окно: с одного IP / всего
HEX64 = re.compile(r"[0-9a-f]{64}")
CTL_TIMEOUT = 5.0  # с без событий/hb - сеанс управления закрывается
MAX_FILE = 4 << 30
MIN_FREE = 200 << 20  # столько места должно остаться после приёма файла
DH_P = int(
    "ffffffffffffffffc90fdaa22168c234c4c6628b80dc1cd129024e088a67cc74"
    "020bbea63b139b22514a08798e3404ddef9519b3cd3a431b302b0a6df25f1437"
    "4fe1356d6d51c245e485b576625e7ec6f44c42e9a637ed6b0bff5cb6f406b7ed"
    "ee386bfb5a899fa5ae9f24117c4b1fe649286651ece45b3dc2007cb8a163bf05"
    "98da48361c55d39a69163fa8fd24cf5f83655d23dca3ad961c62f356208552bb"
    "9ed529077096966d670c354e4abc9804f1746c08ca18217c32905e462e36ce3b"
    "e39e772c180e86039b2783a2ec07a28fb5c55df06f4c52c9de2bcbf695581718"
    "3995497cea956ae515d2261898fa051015728e5a8aacaa68ffffffffffffffff", 16)


class Deny(Exception):
    """Отказ с HTTP-кодом и коротким текстом из PROTOCOL §2."""
    def __init__(self, code, text):
        super().__init__(text)
        self.code, self.text = code, text


# ---------- криптография (§2, §5) ----------

def canon(path, params):
    return path + "\n" + "&".join(f"{k}={params[k]}" for k in sorted(params) if k != "s")


def sign(key, path, params):
    return hmac.new(key.encode(), canon(path, params).encode("utf-8"), hashlib.sha256).hexdigest()


def parse_query(q):
    """k=v&... -> dict, значения percent-декодированы ('+' остаётся плюсом, как в admin.raw). Повтор ключа - отказ."""
    out = {}
    for part in q.split("&") if q else []:
        k, _, v = part.partition("=")
        k = unquote(k)
        if k in out:
            raise Deny(403, "bad sig")
        out[k] = unquote(v)
    return out


def dh_keypair():
    x = 2 + secrets.randbelow(1 << 256)
    return x, format(pow(2, x, DH_P), "x")


HEXNUM = re.compile(r"[1-9a-f][0-9a-f]{0,511}")


def dh_secret(x, peer_hex):
    """S = пир^x mod p как 256 байт big-endian; пир вне 1 < X < p-1 или не в каноническом виде - ValueError."""
    if not HEXNUM.fullmatch(peer_hex or ""):
        raise ValueError("bad dh value")
    y = int(peer_hex, 16)
    if not 1 < y < DH_P - 1:
        raise ValueError("bad dh value")
    return pow(y, x, DH_P).to_bytes(256, "big")


def pair_T(pair_id, nh, A, B):
    return f"caspian-pair-v1|{pair_id}|{nh}|{A}|{B}"


def _mac(key, msg):
    return hmac.new(key, msg.encode("utf-8"), hashlib.sha256).digest()


def pair_mk(S, code, T):
    return _mac(S, f"mk|{code}|{T}")


def pair_proof(mk, T):
    return _mac(mk, "board|" + T).hex()


def pair_wrap(mk, T, host_id, K):
    """K (32 байта) -> (ct hex, tag hex) для ответа /pair/finish."""
    ct = bytes(a ^ b for a, b in zip(K, _mac(mk, "wrap|" + T))).hex()
    return ct, _mac(mk, f"host|{ct}|{T}|{host_id}").hex()


def pair_sas(mk, T):
    """SAS (PROTOCOL §5 п.4а): 4 цифры от mk (не от S: посредник не знает код и не может подобрать nh под нужный SAS)."""
    return f"{int.from_bytes(_mac(mk, 'sas|' + T)[:4], 'big') % 10000:04d}"


def mutual(key, who, c, a):
    """Доказательство знания K (PROTOCOL §2а): who = "host" (ответ /host/info) или "board" (ответ /h/hello)."""
    return hmac.new(key.encode(), f"{who}|{c}|{a}".encode("utf-8"), hashlib.sha256).hexdigest()


class Guard:
    """Как Sign.Guard: номер принимается, если он новее maxN-120 с и ещё не встречался.
    floor - номера до него отвергаем без разбора: так после перезапуска ПК перехваченный запрос не пройдёт заново."""
    def __init__(self, maxn=0):
        self.maxn, self.floor, self.seen, self.pruned = maxn, (maxn + 1_000_000 if maxn else 0), set(), maxn

    def accept(self, n):
        if n <= max(self.floor, self.maxn - WINDOW) or n in self.seen:
            return False
        self.seen.add(n)
        self.maxn = max(self.maxn, n)
        if self.maxn - self.pruned > 5_000_000:  # чистим не на каждый запрос: при 120 запросах/с это сотни тысяч операций
            self.seen = {x for x in self.seen if x > self.maxn - WINDOW}
            self.pruned = self.maxn
        return True


# ---------- имена файлов, приём (§6 /files/put) ----------

RESERVED = re.compile(r"(CON|PRN|AUX|NUL|CONIN\$|CONOUT\$|CLOCK\$|COM[0-9]|LPT[0-9])", re.I)
# bidi-управление, нулевая ширина, BOM: имя файла не должно выглядеть иначе, чем оно есть («exe.txt» наоборот)
INVISIBLE = re.compile("[\u061c\u200b-\u200f\u202a-\u202e\u2060-\u2069\ufeff]")


def clean_name(name):
    """Имя от доски -> безопасное имя файла Windows: без путей и дисков, запрещённых символов и зарезервированных имён."""
    name = str(name).replace("\\", "/").split("/")[-1]
    name = re.sub(r'[<>:"|?*\x00-\x1f\x7f-\x9f]', "_", INVISIBLE.sub("", name)).strip().rstrip(". ")
    if not name:
        raise ValueError("bad name")
    # NFKC: «COM¹» и «ＣＯＮ» Windows тоже считает устройствами
    if RESERVED.fullmatch(unicodedata.normalize("NFKC", name.split(".")[0]).strip()):
        name = "_" + name
    if len(name) > 120:
        root, ext = os.path.splitext(name)
        name = root[:max(1, 120 - len(ext[:20]))] + ext[:20]
    return name


def receive_dir(board):
    base = os.environ.get("USERPROFILE") or os.path.expanduser("~")
    return os.path.join(base, "CaspianShare", "Received", board)


_reserved, _rlock = 0, threading.Lock()  # байт, уже обещанных идущим загрузкам (shortcut: один счётчик на все диски)


def clean_parts(root=None, older=86400):
    """Осиротевшие .part (обрыв, перезапуск ПК) старше суток в папке Received. Возвращает сколько удалено."""
    root, n = root or os.path.dirname(receive_dir("x")), 0
    for d, _, files in os.walk(root):
        for f in files:
            p = os.path.join(d, f)
            try:
                if f.endswith(".part") and time.time() - os.path.getmtime(p) > older:
                    os.remove(p)
                    n += 1
            except OSError:
                pass
    return n


def receive(rfile, size, sha, name, folder):
    """Читает ровно size байт из rfile в .part, сверяет sha256, переименовывает (коллизия -> «имя (2).ext"). Возвращает итоговое имя."""
    name = clean_name(name)
    sha = str(sha).lower()
    if not re.fullmatch(r"[0-9a-f]{64}", sha):
        raise Deny(400, "bad sha")
    if not 0 <= size <= MAX_FILE:
        raise Deny(413, "too large")
    global _reserved
    os.makedirs(folder, exist_ok=True)
    with _rlock:  # параллельные загрузки делят одно свободное место
        if shutil.disk_usage(folder).free < size + _reserved + MIN_FREE:
            raise Deny(507, "no space")
        _reserved += size
    try:
        return _receive(rfile, size, sha, name, folder)
    finally:
        with _rlock:
            _reserved -= size


def _receive(rfile, size, sha, name, folder):
    part = os.path.join(folder, f".{secrets.token_hex(6)}.part")
    h, left = hashlib.sha256(), size
    try:
        with open(part, "xb") as f:
            while left:
                b = rfile.read(min(left, 1 << 20))
                if not b:
                    raise Deny(400, "short body")
                h.update(b)
                f.write(b)
                left -= len(b)
        if not hmac.compare_digest(h.hexdigest(), sha):
            raise Deny(422, "bad sha")
        root, ext = os.path.splitext(name)
        for i in itertools.count(1):
            final = os.path.join(folder, name if i == 1 else f"{root} ({i}){ext}")
            try:
                open(final, "xb").close()  # занимаем имя атомарно, затем заменяем нашим файлом
                break
            except FileExistsError:
                pass
        os.replace(part, final)
        return os.path.basename(final)
    finally:
        try:
            os.remove(part)
        except OSError:
            pass


# ---------- запросы Host -> доска (§8): /h/cast, /h/stop, /h/files/put ----------

class BoardError(Exception):
    """Доска не ответила или ответила отказом. text - понятная причина для окна, code - HTTP-код (0 - ответа не было)."""
    def __init__(self, code, text):
        super().__init__(text)
        self.code, self.text = code, text


BOARD_ERRORS = {
    "bad sig": "Доска не признала этот ПК: привязка на доске удалена или устарела. Привяжите доску заново.",
    "bad port": "Доска отвергла порт трансляции.",
    "not found": "На доске старая версия приложения: обновите CaspianScreen на доске.",
    "bad request": "Доска отвергла запрос (размер или контрольная сумма).",
    "bad size": "Доска отвергла размер файла.",
    "bad sha": "Файл повредился при передаче: контрольная сумма не совпала. Отправьте ещё раз.",
    "too large": "Файл слишком большой для доски.",
    "no space": "На доске не хватает места для файла.",
    "rename failed": "Доска не смогла сохранить файл.",
    "receive failed": "Доска не смогла принять файл.",
}


def board_reason(code, text):
    """Ответ агента доски -> понятная причина. 403 в первую очередь означает: доска не знает этот ПК."""
    text = (text or "").strip()
    return BOARD_ERRORS.get(text) or f"Доска отказала: {text or 'HTTP ' + str(code)}"


def sign_out(key, host_id, path, params, n, a):
    """Подписанные параметры запроса к доске: h=<host_id>, a=<ip:порт доски>, n, s. Подпись как в §2, но параметр h вместо d;
    значения - строки, в подписи - до percent-кодирования (доска подписывает раскодированные)."""
    p = {k: str(v) for k, v in params.items()} | {"h": host_id, "n": str(n), "a": a}
    return p | {"s": sign(key, path, p)}


def _query(signed):
    return urlencode(signed, quote_via=quote)  # quote, не «+»: Android Uri не превращает «+» в пробел


def _net_error(e):
    if isinstance(e, (socket.timeout, TimeoutError)):
        return BoardError(0, "Доска не отвечает (время ожидания вышло). Проверьте, что она включена и в той же сети.")
    if isinstance(e, ConnectionRefusedError):
        return BoardError(0, "Доска отказала в соединении: приложение CaspianScreen на ней, видимо, закрыто.")
    return BoardError(0, "Доска недоступна. Проверьте, что она включена и в той же сети.")


def board_get(ip, port, path, signed, timeout=6):
    """GET к агенту доски. Возвращает (код, текст); сеть недоступна - BoardError."""
    c = http.client.HTTPConnection(ip, port, timeout=timeout)
    try:
        c.request("GET", f"{path}?{_query(signed)}")
        r = c.getresponse()
        return r.status, r.read(512).decode("utf-8", "replace")
    except (OSError, http.client.HTTPException) as e:
        raise _net_error(e) from None
    finally:
        c.close()


class Cancelled(Exception):
    pass


def board_put(ip, port, path, signed, f, size, progress=None, cancelled=None, rate=None, timeout=30):
    """POST потоком тела из файла f (ровно size байт). progress(отправлено), cancelled() -> bool, rate() -> байт/с или 0
    (ограничение скорости, чтобы файл не душил трансляцию). Возвращает (код, текст)."""
    c = http.client.HTTPConnection(ip, port, timeout=timeout)
    try:
        c.putrequest("POST", f"{path}?{_query(signed)}", skip_accept_encoding=True)
        c.putheader("Content-Length", str(size))
        c.putheader("Content-Type", "application/octet-stream")
        c.endheaders()
        sent, t0 = 0, time.monotonic()
        try:
            while sent < size:
                if cancelled and cancelled():
                    raise Cancelled()
                b = f.read(min(65536, size - sent))
                if not b:
                    raise BoardError(0, "Файл изменился во время отправки.")
                c.send(b)
                sent += len(b)
                if progress:
                    progress(sent)
                lim = rate() if rate else 0
                if lim and (wait := sent / lim - (time.monotonic() - t0)) > 0:
                    time.sleep(min(wait, 1))
        except (ConnectionResetError, BrokenPipeError, ConnectionAbortedError):
            pass  # доска отказала (403, 413, 507) и закрыла соединение, не дочитав тело: её ответ мог дойти
        try:
            r = c.getresponse()
        except (OSError, http.client.HTTPException):
            if sent < size:
                raise BoardError(0, "Доска оборвала передачу: возможно, не хватает места, файл слишком большой "
                                    "или доска отказала в запросе.") from None
            raise
        return r.status, r.read(512).decode("utf-8", "replace")
    except (OSError, http.client.HTTPException) as e:
        raise _net_error(e) from None
    finally:
        c.close()


# ---------- разбор MPEG-TS (звук только тем, у кого есть право audio) ----------

AUDIO_TYPES = (0x03, 0x04, 0x0F, 0x11, 0x81, 0x87)


def ts_audio_pids(pkt):
    """PID звука из TS-пакета PMT (PMT ffmpeg умещается в один пакет); пусто, если разобрать нельзя."""
    try:
        if len(pkt) != 188 or pkt[0] != 0x47 or not pkt[1] & 0x40 or not pkt[3] & 0x10:
            return set()
        i = 5 + pkt[4] if pkt[3] & 0x20 else 4
        i += 1 + pkt[i]  # pointer_field
        if pkt[i] != 2:
            return set()
        end = min(i + 3 + ((pkt[i + 1] & 0x0F) << 8 | pkt[i + 2]) - 4, 188)  # без CRC
        j, out = i + 12 + ((pkt[i + 10] & 0x0F) << 8 | pkt[i + 11]), set()
        while j + 5 <= end:
            if pkt[j] in AUDIO_TYPES:
                out.add((pkt[j + 1] & 0x1F) << 8 | pkt[j + 2])
            j += 5 + ((pkt[j + 3] & 0x0F) << 8 | pkt[j + 4])
        return out
    except IndexError:
        return set()


def ts_strip(data, pids):
    """Убирает из куска TS пакеты с данными PID."""
    if not pids:
        return data
    return b"".join(data[i:i + 188] for i in range(0, len(data), 188) if ((data[i + 1] & 0x1F) << 8 | data[i + 2]) not in pids)


# ---------- Host ----------

def _label(s, n):
    """Подпись от доски (имя, модель) - только текст для людей: без управляющих символов, ограниченная."""
    return re.sub(r"[\x00-\x1f\x7f]", " ", str(s or "")).strip()[:n]


class Host:
    def __init__(self, dir=None, log=None, name=None, now=time.time, acl=False):
        self.dir = dir or os.path.join(os.environ.get("APPDATA", "."), "CaspianScreen")
        self.log_cb, self.name, self.now = log, name or (lambda: "PC"), now
        self.lock = threading.RLock()
        self.pair_wait = PAIR_WAIT
        self.win = None  # окно сопряжения: {code, expires, bad, used, temp_hours}
        self.sessions = {}  # pair_id -> данные после /pair/begin
        self.pending = None  # запрос, ждущий решения пользователя
        self.conns, self._tok = {}, itertools.count(1)
        self.ctl = None
        self.guards, self.fails, self.banned, self.begins, self.rates = {}, {}, {}, {}, {}
        self.temp_keep = lambda: ()  # dev_id, у которых право control выдано трансляцией, идущей прямо сейчас (ставит Caster)
        self.files_cb = None  # files_cb(dev, имя, размер): файл от доски принят (история окна)
        self._out_n, self._out_lock = 0, threading.Lock()
        self._pdir = os.path.join(self.dir, "devices.json")
        os.makedirs(self.dir, exist_ok=True)
        if acl and not os.path.exists(self._pdir):
            self._harden()
        self.host_id = self._load_id()
        try:
            with open(self._pdir, encoding="utf-8") as f:
                self.devs = json.load(f)
        except (OSError, ValueError):
            self.devs = {}
        self.drop_temp_control()  # после перезапуска ПК трансляции нет: выданное на её время право control не должно остаться

    # --- служебное ---
    def log(self, kind, text):
        if self.log_cb:
            try:
                self.log_cb(kind, text)
            except Exception:
                pass

    def _harden(self):
        """Папка данных - только пользователю и системе (ключи досок). Не получилось - не страшно."""
        try:
            subprocess.run(["icacls", self.dir, "/inheritance:r", "/grant:r", f"{os.environ['USERNAME']}:(OI)(CI)F",
                            "/grant:r", "SYSTEM:(OI)(CI)F"], capture_output=True, timeout=10, creationflags=0x08000000)
        except Exception:
            pass

    def _load_id(self):
        p = os.path.join(self.dir, "host.json")
        try:
            with open(p, encoding="utf-8") as f:
                if re.fullmatch(r"[0-9a-f]{16}", hid := json.load(f).get("host_id", "")):
                    return hid
        except (OSError, ValueError, AttributeError):
            pass
        hid = secrets.token_hex(8)
        self._write(p, {"host_id": hid})
        return hid

    @staticmethod
    def _write(path, data):
        with open(path + ".tmp", "w", encoding="utf-8") as f:
            json.dump(data, f, ensure_ascii=False)
        os.replace(path + ".tmp", path)  # целиком или никак

    def save(self):
        with self.lock:
            self._write(self._pdir, self.devs)

    def _view(self, d, dev):
        return {k: v for k, v in dev.items() if k not in ("key", "maxn")} | {"dev_id": d}

    # --- проверка подписанного запроса (§2) ---
    def check(self, path, params, ip, perm=None, body_sha=None, local=None):
        """params - раскодированные значения query. Возвращает запись устройства без ключа или кидает Deny.
        body_sha - sha256 тела или функция, читающая тело (зовётся только после верной подписи по query).
        local - (ip, порт) сокета, на который пришёл запрос: сверяется с параметром a (v1.1, H1)."""
        now = self.now()
        with self.lock:
            if self.banned.get(ip, 0) > now:
                raise Deny(429, "too many failures")
            d, dev = params.get("d", ""), None
            dev = self.devs.get(d) if isinstance(d, str) else None
            if dev is None:
                self._fail(ip, "неизвестное устройство")
                raise Deny(403, "unknown device")
            n, s = params.get("n", ""), params.get("s", "")
            # не-hex в s/bh: compare_digest упал бы на не-ASCII (500); для подписи это просто «плохая подпись»
            ok = bool(re.fullmatch(r"[0-9]{1,19}", n) and HEX64.fullmatch(s)) and hmac.compare_digest(
                sign(dev["key"], path, params), s)
            if ok and local is not None and not self._addr_ok(params.get("a", ""), local):
                self._fail(ip, f"запрос «{dev['name']}» адресован не этому ПК (a={_label(params.get('a'), 40)!r})", "security")
                raise Deny(403, "bad addr")  # номер не тратим: пересланный чужой запрос не должен сжигать настоящий
            if ok and body_sha is not None:
                sha = body_sha() if callable(body_sha) else body_sha
                bh = params.get("bh", "")
                ok = bool(HEX64.fullmatch(bh)) and hmac.compare_digest(sha, bh)
            g = self.guards.get(d)
            if g is None:
                g = self.guards[d] = Guard(dev.get("maxn", 0))
            if not ok or not g.accept(int(n)):  # номер тратится только при верной подписи
                self._fail(ip, f"неверная подпись или повтор запроса от «{dev['name']}»")
                raise Deny(403, "bad sig")
            if g.maxn - dev.get("maxn", 0) >= 1_000_000:  # maxn на диск не чаще раза в секунду потока номеров
                dev["maxn"] = g.maxn
                self.save()
            dev["last_seen"], dev["last_ip"] = now, ip
            if dev.get("blocked"):
                raise Deny(403, "blocked")
            if dev.get("expires") and now >= dev["expires"]:
                raise Deny(403, "expired")
            if perm and perm not in dev["perms"]:
                raise Deny(403, f"no permission: {perm}")
            return self._view(d, dev)

    def _own_ips(self):
        t, ips = getattr(self, "_ips", (0, set()))
        if time.monotonic() - t > 60:
            try:
                ips = {i[4][0] for i in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET)} | {"127.0.0.1"}
            except OSError:
                ips = {"127.0.0.1"}
            self._ips = (time.monotonic(), ips)
        return ips

    def _addr_ok(self, a, local):
        """a = ip:порт, куда доска отправила запрос. Порт обязан совпасть с портом сокета; ip - тот, на который пришло
        соединение, либо другой собственный адрес ПК, но loopback - только если и соединение пришло по loopback."""
        ip, _, port = str(a).rpartition(":")
        if not ip or port != str(local[1]):
            return False
        if ip == local[0]:
            return True
        try:
            if ipaddress.ip_address(ip).is_loopback and not ipaddress.ip_address(local[0]).is_loopback:
                return False
        except ValueError:
            return False
        return ip in self._own_ips()

    def _fail(self, ip, why, kind="auth"):
        now = self.now()
        q = self.fails.setdefault(ip, deque())
        q.append(now)
        while q and q[0] < now - 60:
            q.popleft()
        self.log(kind, f"{ip}: отказ, {why}")
        if len(q) > 10:
            self.banned[ip] = now + 60
            q.clear()
            self.log("security", f"{ip}: больше 10 неудачных запросов за минуту, блок на минуту")

    def check_ip(self, ip):
        with self.lock:
            if self.banned.get(ip, 0) > self.now():
                raise Deny(429, "too many failures")

    def allowed(self, dev_id, perm):
        with self.lock:
            dev = self.devs.get(dev_id)
            return bool(dev and not dev.get("blocked") and perm in dev["perms"])

    def throttle(self, dev_id, per_sec=150):
        """Не чаще per_sec запросов в секунду от устройства."""
        with self.lock:
            sec = int(self.now())
            s, c = self.rates.get(dev_id, (sec, 0))
            c = c + 1 if s == sec else 1
            self.rates[dev_id] = (sec, c)
            if c > per_sec:
                raise Deny(429, "too fast")

    # --- соединения: отзыв закрывает их немедленно ---
    def register(self, dev_id, need, close):
        """Запоминает открытое соединение (close - как его оборвать). need - право, без которого оно жить не может."""
        with self.lock:
            dev = self.devs.get(dev_id)
            if not dev or dev.get("blocked") or need not in dev["perms"]:
                raise Deny(403, "revoked")
            t = next(self._tok)
            self.conns[t] = (dev_id, need, close)
            return t

    def unregister(self, tok):
        with self.lock:
            self.conns.pop(tok, None)

    def _kick(self, pred):
        with self.lock:
            hit = [(t, c[2]) for t, c in self.conns.items() if pred(c)]
            for t, _ in hit:
                del self.conns[t]
        for _, close in hit:  # обрываем вне блокировки: коллбек может звать Host
            try:
                close()
            except Exception:
                pass
        return len(hit)

    def kick(self, dev_id):
        return self._kick(lambda c: c[0] == dev_id)

    def sweep(self):
        """Раз в секунду: просроченные устройства, зависший сеанс управления, старые записи."""
        now = self.now()
        if now - getattr(self, "_parts_t", 0) > 3600:  # при первом вызове (старт) и затем раз в час
            self._parts_t = now
            try:
                clean_parts()
            except Exception:
                pass
        self.drop_temp_control(keep=self.temp_keep())
        with self.lock:
            gone = [(d, v["name"]) for d, v in self.devs.items() if v.get("expires") and now >= v["expires"]]
            stale = self.ctl and now - self.ctl["last"] > CTL_TIMEOUT
            for ip in [i for i, t in self.banned.items() if t <= now]:
                self.banned.pop(ip)
                self.fails.pop(ip, None)
            for ip in [i for i, q in self.fails.items() if not q or q[-1] < now - 60]:
                del self.fails[ip]
            for k in [k for k, (t, _) in self.begins.items() if t < now - 60]:
                del self.begins[k]
            if self.win and (self.win["expires"] <= now):
                self.win = None
        for d, name in gone:
            if self.kick(d):
                self.log("device", f"Срок временного доступа «{name}» истёк")
        if stale:
            self.ctl_end(why="нет сигналов от доски")

    # --- запросы к доскам (§8) ---
    def outbound(self, dev_id, path, a, params=None):
        """Подписанные параметры для запроса Host -> доска. a = "ip:порт" агента доски, как Host его адресует (§2а, в подписи).
        Ключ K - тот же, что у доски для Host; n строго растёт."""
        with self.lock:
            key = self._get(dev_id)["key"]
        with self._out_lock:
            self._out_n = max(self._out_n + 1, time.time_ns() // 1000)
            n = self._out_n
        return sign_out(key, self.host_id, path, params or {}, n, a)

    def mutual_x(self, dev_id, c, a):
        """Поле x ответа /host/info: доказательство, что этот ПК знает K доски (a - из уже проверенного запроса)."""
        with self.lock:
            return mutual(self._get(dev_id)["key"], "host", c, a)

    def verify_board(self, dev_id, ip, port, get=None):
        """GET /h/hello с случайным c: ответ x обязан быть HMAC(K, "board|c|a"). Иначе по этому адресу не та доска
        (подмена объявления по UDP) - BoardError, ни команд, ни файлов туда не уходит."""
        a, c = f"{ip}:{port}", secrets.token_hex(16)
        with self.lock:
            key, name = self._get(dev_id)["key"], self.devs[dev_id]["name"]
        code, text = (get or board_get)(ip, port, "/h/hello", self.outbound(dev_id, "/h/hello", a, {"c": c}))
        if code != 200:
            raise BoardError(code, board_reason(code, text))
        try:
            x = json.loads(text).get("x", "")
        except (ValueError, AttributeError):
            x = ""
        if not (isinstance(x, str) and HEX64.fullmatch(x) and hmac.compare_digest(x, mutual(key, "board", c, a))):
            self.log("security", f"По адресу {a} отвечает не доска «{name}»: нет подтверждения подлинности (возможна подмена адреса)")
            raise BoardError(0, "доска не подтвердила подлинность (возможна подмена адреса)")

    # --- устройства ---
    def devices(self):
        with self.lock:
            online = {c[0] for c in self.conns.values()}
            return sorted((self._view(d, v) | {"online": d in online} for d, v in self.devs.items()),
                          key=lambda x: x["name"].lower())

    def _get(self, dev_id):
        dev = self.devs.get(dev_id)
        if not dev:
            raise KeyError(dev_id)
        return dev

    def set_perms(self, dev_id, perms):
        perms = [p for p in PERMS if p in set(perms)]
        with self.lock:
            dev = self._get(dev_id)
            dev["perms"] = perms
            dev.pop("temp_control", None)  # ручное решение администратора важнее временной выдачи
            self.save()
            name = dev["name"]
        self._kick(lambda c: c[0] == dev_id and c[1] not in perms)
        self.log("device", f"Права «{name}»: {', '.join(perms) or 'нет'}")

    def grant_temp_control(self, dev_id):
        """Право control на время трансляции: признак temp_control лежит в записи устройства и переживает перезапуск ПК."""
        with self.lock:
            dev = self._get(dev_id)
            if "control" in dev["perms"]:
                return False
            dev["perms"] = [p for p in PERMS if p in {*dev["perms"], "control"}]
            dev["temp_control"] = True
            self.save()
            return True

    def drop_temp_control(self, only=None, keep=()):
        """Снимает выданное трансляцией право control (кроме dev_id из keep) и рвёт сеанс управления."""
        with self.lock:
            hit = [d for d, v in self.devs.items() if v.get("temp_control") and d not in keep and only in (None, d)]
            for d in hit:
                v = self.devs[d]
                v["perms"] = [p for p in v["perms"] if p != "control"]
                v.pop("temp_control")
            if hit:
                self.save()
            names = [self.devs[d]["name"] for d in hit]
        for d in hit:
            self._kick(lambda c, d=d: c[0] == d and c[1] == "control")
        for n in names:
            self.log("device", f"Право «Управление» у «{n}» снято: трансляция не идёт")

    def rename(self, dev_id, name, room=""):
        with self.lock:
            dev = self._get(dev_id)
            dev["name"], dev["room"] = _label(name, 60) or dev["name"], _label(room, 30)
            self.save()

    def block(self, dev_id, on=True):
        with self.lock:
            dev = self._get(dev_id)
            dev["blocked"] = bool(on)
            self.save()
            name = dev["name"]
        if on:
            self.kick(dev_id)
        self.log("device", f"«{name}» {'заблокирована' if on else 'разблокирована'}")

    def remove(self, dev_id):
        with self.lock:
            name = self._get(dev_id)["name"]
            del self.devs[dev_id]
            self.guards.pop(dev_id, None)
            self.save()
        self.kick(dev_id)
        self.log("device", f"Привязка «{name}» отозвана")

    # --- сопряжение (§5) ---
    def open_pairing(self, temp_hours=None):
        with self.lock:
            self.win = {"code": f"{secrets.randbelow(10 ** 6):06d}", "expires": self.now() + PAIR_TTL, "bad": 0,
                        "used": False, "temp_hours": temp_hours, "begins": 0}
            self.sessions.clear()
        self.log("pair", "Окно сопряжения открыто")
        return {"code": self.win["code"], "expires": self.win["expires"]}

    def close_pairing(self):
        with self.lock:
            self.win = None
            self.sessions.clear()

    def _win_open(self):
        w = self.win
        return bool(w and not w["used"] and w["expires"] > self.now())

    def pairing_open(self):
        with self.lock:
            return self._win_open()

    def pairing_state(self):
        with self.lock:
            o = self._win_open()
            p = self.pending
            return {"open": o, "code": self.win["code"] if o else None, "expires": self.win["expires"] if o else 0,
                    "pending": {k: p[k] for k in ("pair_id", "name", "model", "ip", "app", "sas", "replaces")} if p else None}

    def pair_begin(self, body, ip):
        """POST /pair/begin: JSON {dev_id, name, model, app, A} -> {pair_id, nh, B, host_id, host_name}."""
        self.check_ip(ip)
        now = self.now()
        with self.lock:
            if not self._win_open():
                raise Deny(403, "pairing off")
            t, c = self.begins.get(ip, (now, 0))
            t, c = (t, c + 1) if t > now - 60 else (now, 1)
            self.begins[ip] = (t, c)
            if c > 10:
                raise Deny(429, "too many requests")
            d = str(body.get("dev_id", ""))
            if not re.fullmatch(r"[A-Za-z0-9_-]{1,32}", d):
                raise Deny(400, "bad dev_id")
            if self.devs.get(d, {}).get("blocked"):
                raise Deny(403, "blocked")
            A = str(body.get("A", ""))
            try:
                x, B = dh_keypair()
                S = dh_secret(x, A)
            except ValueError:
                raise Deny(400, "bad A") from None
            # посредник не должен перебирать A/nh под нужный SAS: с одного IP за окно 3 begin, всего 10 (чужой IP не гасит окно в одиночку)
            bips = self.win.setdefault("bips", {})
            if bips.get(ip, 0) >= PAIR_BEGINS or self.win["begins"] >= PAIR_BEGINS_ALL:
                raise Deny(403, "pairing busy")
            bips[ip] = bips.get(ip, 0) + 1
            self.win["begins"] += 1
            for k in [k for k, s in self.sessions.items() if s["t"] < now - 120 or s["ip"] == ip]:
                del self.sessions[k]  # у одной доски одна незавершённая попытка; старые - в мусор
            if len(self.sessions) >= 8:
                raise Deny(429, "too many requests")
            pid, nh = secrets.token_hex(8), secrets.token_hex(16)
            self.sessions[pid] = {"dev_id": d, "name": _label(body.get("name"), 60) or d, "model": _label(body.get("model"), 60),
                                  "app": _label(body.get("app"), 20), "ip": ip, "t": now, "S": S, "T": pair_T(pid, nh, A, B)}
            return {"pair_id": pid, "nh": nh, "B": B, "host_id": self.host_id, "host_name": self.name()}

    def pair_finish(self, body, ip):
        """POST /pair/finish: JSON {pair_id, proof}. Блокируется до решения пользователя (до 90 с)."""
        self.check_ip(ip)
        with self.lock:
            pid = str(body.get("pair_id", ""))
            s = self.sessions.get(pid)
            if not self._win_open():
                raise Deny(403, "pairing off")
            if not s or s["ip"] != ip:
                raise Deny(403, "bad code")
            del self.sessions[pid]  # одна попытка на сеанс: перебор идёт через /pair/begin и счётчик окна
            mk = pair_mk(s["S"], self.win["code"], s["T"])
            if not hmac.compare_digest(pair_proof(mk, s["T"]).encode(), str(body.get("proof", "")).encode()):
                self.win["bad"] += 1
                if self.win["bad"] >= PAIR_TRIES:
                    self.win = None
                    self.sessions.clear()
                    self.log("security", f"Окно сопряжения закрыто: {PAIR_TRIES} неверных кодов (последний с {ip})")
                else:
                    self.log("pair", f"Неверный код сопряжения с {ip}")
                raise Deny(403, "bad code")
            self.win["used"] = True  # код использован
            old = self.devs.get(s["dev_id"])
            p = self.pending = {"pair_id": pid, "name": s["name"], "model": s["model"], "ip": ip, "app": s["app"],
                                "dev_id": s["dev_id"], "mk": mk, "T": s["T"], "ev": threading.Event(), "res": None,
                                "temp_hours": self.win["temp_hours"], "sas": pair_sas(mk, s["T"]),
                                "replaces": {"name": old["name"], "ip": old.get("last_ip")} if old else None}
        self.log("pair", f"«{p['name']}» ({p['model']}, {ip}) просит привязку")
        p["ev"].wait(self.pair_wait)
        with self.lock:
            if self.pending is p:
                self.pending, self.win = None, None
                p["res"] = {"status": "timeout"}
                self.log("pair", f"«{p['name']}»: время на подтверждение вышло")
            return p["res"]

    def _decide(self, pair_id, res_fn):
        with self.lock:
            p = self.pending
            if not p or p["pair_id"] != pair_id:
                return False
            p["res"] = res_fn(p)
            self.pending, self.win = None, None
            p["ev"].set()
            return True

    def approve(self, pair_id):
        def make(p):
            K, now = secrets.token_bytes(32), self.now()
            old = self.devs.get(p["dev_id"], {})
            temp = bool(p["temp_hours"])
            perms = list(TEMP_PERMS if temp else DEFAULT_PERMS)  # права при повторной привязке не наследуются (M3)
            self.devs[p["dev_id"]] = {"name": old.get("name", p["name"]), "room": old.get("room", ""), "model": p["model"],
                                      "app": p["app"], "key": K.hex(), "perms": perms, "blocked": bool(old.get("blocked")),
                                      "created": now,
                                      "last_seen": now, "last_ip": p["ip"], "maxn": 0, "temp": temp,
                                      "expires": now + p["temp_hours"] * 3600 if temp else None}
            self.guards.pop(p["dev_id"], None)
            self.save()
            ct, tag = pair_wrap(p["mk"], p["T"], self.host_id, K)
            return {"status": "ok", "ct": ct, "tag": tag, "host_id": self.host_id, "host_name": self.name(), "perms": perms}
        dev = (self.pending or {}).get("dev_id")
        ok = self._decide(pair_id, make)
        if ok:
            self.kick(dev)  # старые соединения жили на старом ключе и старых правах
            self.log("pair", "Доска привязана")
        return ok

    def deny(self, pair_id):
        ok = self._decide(pair_id, lambda p: {"status": "denied"})
        if ok:
            self.log("pair", "Привязка отклонена")
        return ok

    # --- сеанс управления (§6-7): один управляющий ---
    def control_free(self):
        with self.lock:
            return not self.ctl

    def control_state(self):
        with self.lock:
            c = self.ctl
            return {"dev_id": c["dev"], "name": c["name"], "since": c["since"]} if c else None

    def ctl_begin(self, dev_id, session, on_close):
        """Занимает управление. on_close(why) вызывается один раз при любом завершении (отпустить кнопки и клавиши)."""
        with self.lock:
            if self.ctl and self.ctl["dev"] != dev_id and self.now() - self.ctl["last"] <= CTL_TIMEOUT:
                raise Deny(409, "busy")
            self.ctl_end(why="заменён новым сеансом")
            tok = self.register(dev_id, "control", lambda: self.ctl_end(dev_id, session, "права отозваны"))
            now = self.now()
            self.ctl = {"dev": dev_id, "session": session, "tok": tok, "last": now, "since": now,
                        "name": self.devs[dev_id]["name"], "close": on_close}
            name = self.ctl["name"]
        self.log("control", f"«{name}» управляет ПК")

    def ctl_touch(self, dev_id, session):
        with self.lock:
            c = self.ctl
            if not c or c["dev"] != dev_id or c["session"] != session:
                return False
            c["last"] = self.now()
            return True

    def ctl_end(self, dev_id=None, session=None, why="закрыт"):
        with self.lock:
            c = self.ctl
            if not c or (dev_id and c["dev"] != dev_id) or (session and c["session"] != session):
                return False
            self.ctl = None
            self.conns.pop(c["tok"], None)
            try:
                c["close"](why)
            except Exception:
                pass
        self.log("control", f"Управление завершено: «{c['name']}» ({why})")
        return True

    def stop_control(self):
        return self.ctl_end(why="прекращено на ПК")

    # --- приём файлов ---
    def put_file(self, dev, rfile, params):
        """/files/put после проверки подписи: сохраняет файл от доски, возвращает итоговое имя."""
        try:
            size, name = int(params.get("size", "")), clean_name(params.get("name", ""))
        except ValueError:
            raise Deny(400, "bad request") from None
        try:
            folder = receive_dir(clean_name(dev["name"]))
        except ValueError:
            folder = receive_dir(dev["dev_id"])
        final = receive(rfile, size, params.get("sha", ""), name, folder)
        self.log("files", f"Получен файл «{final}» ({size} байт) от «{dev['name']}»")
        if self.files_cb:
            try:
                self.files_cb(dev, final, size)
            except Exception:
                pass
        return final
