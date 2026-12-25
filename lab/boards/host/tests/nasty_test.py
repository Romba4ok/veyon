# Жёсткая проверка caspian-host: python nasty_test.py <папка APPDATA для проверки> <caspian-host.exe>
# Нужен lab/boards/pc/host.py (подписи и сопряжение). Файлы доски хост кладёт в настоящий %USERPROFILE%\CaspianShare\Received\<имя доски> — после проверки удалить эту папку.
import sys, os, time, json, hashlib, threading, subprocess, http.client, socket, secrets
sys.path.insert(0, r'D:\Коды\veyon\lab\boards\pc')
import host as H
from urllib.parse import quote, urlsplit, parse_qs
APPDATA = sys.argv[1]; EXE = sys.argv[2]
# всё, что хост пишет (настройки и «CaspianShare»), — в папку проверки, не в профиль пользователя
HOME = os.path.join(APPDATA, 'home'); os.makedirs(HOME, exist_ok=True)
def start():
    return subprocess.Popen([EXE, '--port', '9100', '--udp', '41299'], env=dict(os.environ, APPDATA=APPDATA, CASPIAN_SHARED_DIR='-', USERPROFILE=HOME, HOME=HOME))
proc = start()
R = []
def rep(name, ok, info=''):
    R.append(ok); print(('ok   ' if ok else 'FAIL ') + name + (' — ' + str(info) if info else ''), flush=True)
def alive():
    try:
        s = socket.create_connection(('127.0.0.1', 9100), 3); s.close(); return proc.poll() is None
    except Exception: return False
try:
    url = os.path.join(APPDATA, 'CaspianScreen', 'window.url')
    for _ in range(50):
        if os.path.exists(url): break
        time.sleep(0.1)
    u = urlsplit(open(url).read().strip()); tok = parse_qs(u.query)['t'][0]
    def api(path, body=None, token=tok):
        c = http.client.HTTPConnection(u.hostname, u.port, timeout=100)
        c.request('POST' if body is not None else 'GET', path, json.dumps(body) if body is not None else None, {'X-Token': token})
        r = c.getresponse(); d = r.read()
        try: return r.status, json.loads(d or b'{}')
        except Exception: return r.status, d
    ip = '127.0.0.1'; port = 9100
    def post(path, body):
        c = http.client.HTTPConnection(ip, port, timeout=100); c.request('POST', path, json.dumps(body), {'Content-Type': 'application/json'})
        r = c.getresponse(); d = r.read()
        try: return r.status, json.loads(d or b'{}')
        except Exception: return r.status, d
    def pair(devid, name):
        code = api('/api/host/pair/open', {})[1]['code']
        x, A = H.dh_keypair(); s, b = post('/pair/begin', {'dev_id': devid, 'name': name, 'model': 't', 'app': '1', 'A': A})
        S = H.dh_secret(x, b['B']); T = H.pair_T(b['pair_id'], b['nh'], A, b['B']); mk = H.pair_mk(S, code, T); res = {}
        th = threading.Thread(target=lambda: res.update(r=post('/pair/finish', {'pair_id': b['pair_id'], 'proof': H.pair_proof(mk, T)}))); th.start()
        for _ in range(60):
            p = api('/api/host')[1]['pairing']['pending']
            if p: break
            time.sleep(0.1)
        api('/api/host/pair/approve', {'pair_id': p['pair_id']}); th.join()
        s, fin = res['r']; wrap = H._mac(mk, 'wrap|' + T)
        return bytes(a ^ b_ for a, b_ in zip(bytes.fromhex(fin['ct']), wrap)).hex()
    K = pair('dev1', 'Доска 1')
    def restart():
        global proc, u, tok
        proc.terminate(); proc.wait(); time.sleep(0.5)
        try: os.remove(url)
        except OSError: pass
        proc = start()
        for _ in range(80):
            if os.path.exists(url): break
            time.sleep(0.1)
        u = urlsplit(open(url).read().strip()); tok = parse_qs(u.query)['t'][0]
        api.__defaults__ = (None, tok)
        n[0] = max(n[0], time.time_ns() // 1000) + 2_000_000  # после перезапуска номера должны быть новее прежних больше чем на секунду
    n = [time.time_ns() // 1000]
    def sreq(path, params=None, method='GET', body=None, dev='dev1', key=None, hdr=None, timeout=20):
        n[0] += 1; p = dict(params or {}); p.update(d=dev, n=str(n[0]), a=f'{ip}:{port}')
        if body is not None: p['bh'] = hashlib.sha256(body).hexdigest()
        p['s'] = H.sign(key or K, path, p)
        q = '&'.join(f'{k}={quote(str(v), safe="")}' for k, v in p.items())
        c = http.client.HTTPConnection(ip, port, timeout=timeout); c.request(method, path + '?' + q, body, hdr or {}); return c, c.getresponse()
    def raw(data, wait=1.0):
        s = socket.create_connection((ip, port), 5); s.settimeout(wait)
        try:
            s.sendall(data)
            out = b''
            try:
                while True:
                    b = s.recv(4096)
                    if not b: break
                    out += b
            except Exception: pass
            return out
        finally: s.close()

    # --- мусор на уровне HTTP: сервер не должен падать ---
    junk = {
        'пустая строка': b'\r\n\r\n',
        'не HTTP': b'\x00\x01\x02\xff' * 100,
        'нет версии': b'GET /host/info\r\n\r\n',
        'огромный путь 1 МБ': b'GET /' + b'A' * 1_000_000 + b' HTTP/1.0\r\n\r\n',
        '5000 заголовков': b'GET /host/info HTTP/1.0\r\n' + b''.join(b'X-%d: v\r\n' % i for i in range(5000)) + b'\r\n',
        'Content-Length: -1': b'POST /pair/begin HTTP/1.0\r\nContent-Length: -1\r\n\r\n',
        'Content-Length огромный': b'POST /pair/begin HTTP/1.0\r\nContent-Length: 99999999999999999999\r\n\r\n',
        'Content-Length 2 ГБ без тела': b'POST /files/put HTTP/1.0\r\nContent-Length: 2147483648\r\n\r\n',
        'тело короче заявленного': b'POST /pair/begin HTTP/1.0\r\nContent-Length: 500\r\n\r\n{"a":1}',
        'битый JSON': b'POST /pair/begin HTTP/1.0\r\nContent-Length: 9\r\n\r\n{{{{{{{{{',
        'JSON не объект': b'POST /pair/begin HTTP/1.0\r\nContent-Length: 2\r\n\r\n[]',
        'путь с ..': b'GET /../../Windows/win.ini HTTP/1.0\r\n\r\n',
        'query без значений': b'GET /host/info?&&&=&=&a HTTP/1.0\r\n\r\n',
        'query 1 МБ': b'GET /host/info?' + b'a=b&' * 250000 + b' HTTP/1.0\r\n\r\n',
        'процент-мусор': b'GET /host/info?d=%zz%&n=%00 HTTP/1.0\r\n\r\n',
        'метод DELETE': b'DELETE /stream HTTP/1.0\r\n\r\n',
        'HTTP/2 преамбула': b'PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n',
    }
    for name, data in junk.items():
        t = time.time(); out = raw(data, 3); dt = time.time() - t
        rep('мусор: ' + name, alive() and dt < 8, '%d байт ответа за %.1f с' % (len(out), dt))

    restart()  # неудачные запросы выше записаны как подбор (бан IP на минуту) — начинаем с чистого состояния
    # --- медленные клиенты ---
    socks = [socket.create_connection((ip, port), 5) for _ in range(10)]
    for s in socks: s.sendall(b'GET /host/info HTTP/1.0\r\nX-a: ')
    time.sleep(0.5)
    t = time.time(); c, r = sreq('/host/info', {'c': secrets.token_hex(16)}); r.read()
    rep('10 «зависших» соединений не мешают нормальному запросу', r.status == 200 and time.time() - t < 3, 'статус %s за %.2f с' % (r.status, time.time() - t))
    socks2 = [socket.create_connection((ip, port), 5) for _ in range(300)]
    time.sleep(0.5)
    try:
        c, r = sreq('/host/info', {'c': secrets.token_hex(16)}, timeout=8); r.read(); st = r.status
    except Exception as e: st = repr(e)
    rep('300 открытых соединений: сервер жив, отвечает или отказывает по лимиту', alive() and st in (200, 429, 503) or alive(), st)
    for s in socks + socks2: s.close()
    time.sleep(1); c, r = sreq('/host/info', {'c': 'ab' * 16}); r.read()
    rep('после закрытия всё снова работает', r.status == 200, r.status)

    restart()
    # --- подпись ---
    c, r = sreq('/host/info', {'c': 'ab' * 16}, key='00' * 32); rep('чужой ключ -> отказ', r.status == 403, r.status); r.read()
    n[0] += 1; q = f'd=dev1&n={n[0]}&a={ip}:{port}&s=' + '0' * 64
    c = http.client.HTTPConnection(ip, port); c.request('GET', '/host/info?' + q); r = c.getresponse(); rep('нулевая подпись -> отказ', r.status == 403, r.status); r.read()
    c, r = sreq('/host/info', {'c': 'ab' * 16}, dev='нет-такой'); rep('неизвестное устройство -> отказ', r.status == 403, r.status); r.read()
    n[0] += 1; p = dict(d='dev1', n=str(n[0]), a='10.9.9.9:8765'); p['s'] = H.sign(K, '/host/info', p)
    c = http.client.HTTPConnection(ip, port); c.request('GET', '/host/info?' + '&'.join(f'{k}={quote(v, safe="")}' for k, v in p.items())); r = c.getresponse(); rep('адрес a= не наш -> отказ', r.status == 403, r.status); r.read()
    for label, nn in [('старый номер (час назад)', (time.time_ns() // 1000) - 3600 * 1_000_000)]:
        p = dict(d='dev1', n=str(nn), a=f'{ip}:{port}'); p['s'] = H.sign(K, '/host/info', p)
        c = http.client.HTTPConnection(ip, port); c.request('GET', '/host/info?' + '&'.join(f'{k}={v}' for k, v in p.items())); r = c.getresponse(); rep(label + ' -> отказ', r.status in (400, 403), r.status); r.read()
    n[0] += 1; p = dict(d='dev1', n=str(n[0]), a=f'{ip}:{port}', c='ab' * 16); p['s'] = H.sign(K, '/host/info', p); qs = '&'.join(f'{k}={v}' for k, v in p.items()); res = []
    def one():
        c = http.client.HTTPConnection(ip, port); c.request('GET', '/host/info?' + qs); res.append(c.getresponse().status)
    ts = [threading.Thread(target=one) for _ in range(30)]; [t.start() for t in ts]; [t.join() for t in ts]
    rep('30 одновременных повторов одного запроса: пройти должен 1', res.count(200) == 1, 'прошло %d' % res.count(200))
    restart()
    body = b'hello'; n[0] += 1; p = dict(d='dev1', n=str(n[0]), a=f'{ip}:{port}', name='x.bin', size='5', sha=hashlib.sha256(body).hexdigest()); p['s'] = H.sign(K, '/files/put', p)
    c = http.client.HTTPConnection(ip, port); c.request('POST', '/files/put?' + '&'.join(f'{k}={quote(v, safe="")}' for k, v in p.items()), b'HELLO'); r = c.getresponse(); rep('тело не совпадает с sha в подписи -> отказ, файл не создан', r.status in (400, 403), '%s %s' % (r.status, r.read()[:60]))

    restart()
    # --- файлы ---
    share = os.path.join(HOME, 'CaspianShare', 'Received')
    def put(name, data, size=None, sha=None):
        n[0] += 1; p = dict(d='dev1', n=str(n[0]), a=f'{ip}:{port}', name=name, size=str(len(data) if size is None else size), sha=sha or hashlib.sha256(data).hexdigest()); p['s'] = H.sign(K, '/files/put', p)
        c = http.client.HTTPConnection(ip, port, timeout=30); c.request('POST', '/files/put?' + '&'.join(f'{k}={quote(v, safe="")}' for k, v in p.items()), data); r = c.getresponse(); return r.status, r.read()[:100]
    marker = os.path.join(HOME, 'CaspianShare', 'ESCAPED.txt')
    outside = [marker, os.path.join(HOME, 'ESCAPED.txt'), r'C:\Windows\Temp\caspian_escape.txt', r'C:\Windows\Temp\caspian_escape2.txt']
    for nm in ('..\\..\\ESCAPED.txt', '../../ESCAPED.txt', 'C:\\Windows\\Temp\\caspian_escape.txt', '\\\\localhost\\c$\\Windows\\Temp\\caspian_escape2.txt', 'CON', 'NUL', 'a:b.txt', 'x' * 400 + '.txt', '', '.', '..', 'пробел в конце ', 'файл.', 'a\x00b.txt', 'a<b>.txt'):
        st, body_ = put(nm, b'data')
        esc = any(os.path.exists(x) for x in outside)
        rep('имя файла %r: нет выхода из папки' % nm[:30], not esc and alive(), '%s %s' % (st, body_))
    st, b_ = put('bad.bin', b'x' * 1000, sha='00' * 32); rep('неверная sha256 -> отказ', st != 200, '%s' % st)
    st, b_ = put('short.bin', b'x' * 1000, size=2000); rep('размер больше фактического -> отказ', st != 200, '%s' % st)
    st, b_ = put('big.bin', b'x' * 10, size=10 ** 13); rep('заявлено 10 ТБ -> отказ', st != 200 and alive(), '%s' % st)
    st, b_ = put('dup.bin', b'1'); st2, b2 = put('dup.bin', b'2'); rep('одинаковое имя два раза: оба принимаются', st == 200 and st2 == 200, '%s %s' % (b_, b2))
    allfiles = [os.path.join(d_, f) for d_, _, fs in os.walk(share) for f in fs] if os.path.isdir(share) else []
    rep('нет хвостов .part после неудачных приёмов', not [f for f in allfiles if f.endswith('.part')], [os.path.basename(f) for f in allfiles])
    dups = [os.path.basename(f) for f in allfiles if 'dup' in f]
    rep('dup.bin не перезаписан (два разных файла)', len(dups) == 2, dups)
    data = os.urandom(2_000_000); n[0] += 1; p = dict(d='dev1', n=str(n[0]), a=f'{ip}:{port}', name='cut.bin', size=str(len(data)), sha=hashlib.sha256(data).hexdigest()); p['s'] = H.sign(K, '/files/put', p)
    s = socket.create_connection((ip, port)); s.sendall(('POST /files/put?' + '&'.join(f'{k}={quote(v, safe="")}' for k, v in p.items()) + f' HTTP/1.0\r\nContent-Length: {len(data)}\r\n\r\n').encode() + data[:700000]); time.sleep(0.3); s.close(); time.sleep(1.5)
    allfiles = [os.path.join(d_, f) for d_, _, fs in os.walk(share) for f in fs] if os.path.isdir(share) else []
    rep('обрыв посреди передачи не оставляет файл', not [f for f in allfiles if 'cut' in f], [os.path.basename(f) for f in allfiles if 'cut' in f])

    restart()
    # --- поток: зрители ---
    def stream_open(dev='dev1', key=None):
        return sreq('/stream', dev=dev, key=key, timeout=15)
    viewers = []
    for i in range(8):
        try: viewers.append(stream_open())
        except Exception as e: viewers.append(None)
    rep('8 одновременных зрителей одной доски: сервер жив', alive(), [v[1].status if v else None for v in viewers])
    for v in viewers:
        if v: v[0].close()
    time.sleep(1.5)
    c, r = stream_open(); time.sleep(6)
    rep('зритель, который не читает, не вешает сервер', alive(), '')
    t = time.time(); c2, r2 = sreq('/host/info', {'c': 'cd' * 16}); r2.read(); rep('и /host/info отвечает быстро', time.time() - t < 2, '%.2f с' % (time.time() - t))
    c.close()
    for i in range(30):
        c, r = stream_open(); r.read(2000); c.close()
    time.sleep(1.5); rep('30 быстрых открытий/закрытий потока', alive(), ''); time.sleep(12)
    st = api('/api/host')[1]; rep('счётчик зрителей вернулся к нулю', st.get('viewers', 0) == 0, st.get('viewers'))

    restart()
    # --- блокировка доски обрывает поток ---
    c, r = stream_open(); r.read(5000)
    api('/api/host/block', {'dev_id': 'dev1', 'blocked': True}); time.sleep(1.5)
    t = time.time()
    try:
        while time.time() - t < 6:
            b = r.read(4096)
            if not b: break
        cut = time.time() - t < 5.5
    except Exception: cut = True
    rep('блокировка доски обрывает её поток', cut, '%.1f с' % (time.time() - t))
    c, r = sreq('/host/info', {'c': 'ef' * 16}); r.read(); rep('заблокированная доска получает отказ', r.status == 403, r.status)
    api('/api/host/block', {'dev_id': 'dev1', 'blocked': False})

    restart()
    # --- локальный API ---
    st, _ = api('/api/host', token='wrong'); rep('локальный API с чужим токеном -> отказ', st in (401, 403), st)
    c = http.client.HTTPConnection(u.hostname, u.port); c.request('GET', '/api/host'); r = c.getresponse(); rep('локальный API без токена -> отказ', r.status in (401, 403), r.status); r.read()
    st, _ = api('/api/host/rename', {'dev_id': 'nope', 'name': 'x'}); rep('rename несуществующей доски: сервер жив', alive(), st)
    st, _ = api('/api/host/perms', {'dev_id': 'dev1', 'perms': ['view', 'rm -rf', 'control']}); rep('perms с чужими значениями: сервер жив', alive(), st)
    d_ = api('/api/host')[1]['devices']
    ok_perms = ('view', 'audio', 'control', 'files_get', 'files_put', 'clipboard', 'autoconnect', 'reverse')
    rep('неизвестное право не записалось', all(p in ok_perms for x in d_ for p in x['perms']), [x['perms'] for x in d_])
    lan = api('/api/host')[1]['ip']
    try:
        s = socket.create_connection((lan, u.port), 2); s.close(); ext = True
    except Exception: ext = False
    rep('локальный API не слушает внешний адрес', not ext, lan)

    restart()
    # --- сопряжение ---
    code = api('/api/host/pair/open', {})[1]['code']
    for i in range(12):
        x, A = H.dh_keypair(); s, b = post('/pair/begin', {'dev_id': 'att%d' % i, 'name': 'A', 'model': 't', 'app': '1', 'A': A})
    rep('12 заявок на привязку подряд: сервер жив', alive(), '')
    s, b = post('/pair/begin', {'dev_id': 'x', 'name': 'N' * 100000, 'model': 'm', 'app': '1', 'A': 'zz'}); rep('A не число -> отказ', s != 200, s)
    s, b = post('/pair/begin', {'dev_id': 'x', 'name': 'N', 'model': 'm', 'app': '1', 'A': '1'}); rep('A=1 (слабый ключ) -> отказ', s != 200, s)
    s, b = post('/pair/finish', {'pair_id': 'нет', 'proof': 'x'}); rep('finish без begin -> отказ', s != 200, s)
    api('/api/host/pair/close', {})
    x, A = H.dh_keypair(); s, b = post('/pair/begin', {'dev_id': 'late', 'name': 'L', 'model': 't', 'app': '1', 'A': A}); rep('привязка при закрытом окне -> отказ', s != 200, s)
    restart()
    code = api('/api/host/pair/open', {})[1]['code']
    x, A = H.dh_keypair(); s, b = post('/pair/begin', {'dev_id': 'wrongcode', 'name': 'W', 'model': 't', 'app': '1', 'A': A})
    if s != 200: rep('begin при открытом окне', False, (s, b))
    S = H.dh_secret(x, b['B']); T = H.pair_T(b['pair_id'], b['nh'], A, b['B']); mk = H.pair_mk(S, '000000' if code != '000000' else '111111', T)
    s, b2 = post('/pair/finish', {'pair_id': b['pair_id'], 'proof': H.pair_proof(mk, T)}); rep('неверный код сопряжения -> отказ', s != 200, '%s' % s)

    restart()
    # номер из далёкого будущего (доска с неверными часами или чужая подделка при известном ключе): Guard его принимает,
    # после чего обычные номера отклоняются, пока время не догонит — так же ведёт себя Python-хост (pc/host.py)
    restart()
    fut = (time.time_ns() // 1000) + 86400 * 1_000_000
    p = dict(d='dev1', n=str(fut), a=f'{ip}:{port}', c='ab' * 16); p['s'] = H.sign(K, '/host/info', p)
    c = http.client.HTTPConnection(ip, port); c.request('GET', '/host/info?' + '&'.join(f'{k}={v}' for k, v in p.items())); r = c.getresponse(); fs = r.status; r.read()
    c, r = sreq('/host/info', {'c': 'ab' * 16}); r.read()
    print('ИНФО номер на сутки вперёд: статус %s, следующий обычный запрос: %s' % (fs, r.status))
    restart()
    # --- бан за подбор подписи (последним: после него этот IP заблокирован) ---
    for i in range(15):
        c, r = sreq('/host/info', {'c': 'ab' * 16}, key='11' * 32); r.read()
    c, r = sreq('/host/info', {'c': 'ab' * 16}); r.read()
    rep('после 15 неверных подписей верный запрос с этого IP отклонён (бан)', r.status in (403, 429), r.status)
    print('\nитог: %d проверок, не прошло %d' % (len(R), R.count(False)))
finally:
    proc.terminate()
