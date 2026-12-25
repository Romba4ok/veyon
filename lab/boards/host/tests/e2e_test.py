import sys, os, time, json, hashlib, hmac, threading, subprocess, http.client, http.server, secrets
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'pc'))
import host as H
from urllib.parse import quote, urlsplit, parse_qs

APPDATA = sys.argv[1]; EXE = sys.argv[2]
APK = os.path.join(APPDATA, 'apk'); os.makedirs(APK, exist_ok=True)  # «приложение для досок», которое раздаёт ПК
APK_BYTES = os.urandom(300_000)
open(os.path.join(APK, 'CaspianScreen-arm64.apk'), 'wb').write(APK_BYTES)
open(os.path.join(APK, 'CaspianScreen.version'), 'w').write('1.4.1+10')
env = dict(os.environ, APPDATA=APPDATA, CASPIAN_SHARED_DIR='-', CASPIAN_CTL_DRY='1', CASPIAN_APK_DIR=APK)
proc = subprocess.Popen([EXE, '--port', '9100', '--udp', '41299'], env=env)
try:
    d = os.path.join(APPDATA, 'CaspianScreen'); url = os.path.join(d, 'window.url')
    for _ in range(50):
        if os.path.exists(url): break
        time.sleep(0.1)
    wurl = open(url).read().strip()
    u = urlsplit(wurl); tok = parse_qs(u.query)['t'][0]
    def api(path, body=None):
        c = http.client.HTTPConnection(u.hostname, u.port, timeout=100)
        c.request('POST' if body is not None else 'GET', path, json.dumps(body) if body is not None else None, {'X-Token': tok})
        r = c.getresponse(); return json.loads(r.read() or b'{}')
    st = api('/api/host'); print('host:', st['name'], st['ip'], st['port'], 'pairing', st['pairing']['open'])
    port = st['port']; ip = '127.0.0.1'
    code = api('/api/host/pair/open', {})['code']; print('код сопряжения получен')
    def post(path, body):
        c = http.client.HTTPConnection(ip, port, timeout=100)
        c.request('POST', path, json.dumps(body), {'Content-Type': 'application/json'})
        r = c.getresponse(); return r.status, json.loads(r.read() or b'{}')
    x, A = H.dh_keypair()
    s, b = post('/pair/begin', {'dev_id': 'testboard1', 'name': 'Тестовая доска', 'model': 'test', 'app': '1', 'A': A}); assert s == 200, (s, b)
    S = H.dh_secret(x, b['B']); T = H.pair_T(b['pair_id'], b['nh'], A, b['B']); mk = H.pair_mk(S, code, T)
    res = {}
    th = threading.Thread(target=lambda: res.update(r=post('/pair/finish', {'pair_id': b['pair_id'], 'proof': H.pair_proof(mk, T)})))
    th.start()
    pend = None
    for _ in range(50):
        p = api('/api/host')['pairing']['pending']
        if p: pend = p; break
        time.sleep(0.1)
    assert pend and pend['sas'] == H.pair_sas(mk, T), ('SAS не совпал', pend)
    print('SAS совпал:', pend['sas']); api('/api/host/pair/approve', {'pair_id': pend['pair_id']}); th.join()
    s, fin = res['r']; assert s == 200 and fin['status'] == 'ok', res
    wrap = H._mac(mk, 'wrap|' + T); K = bytes(a ^ b_ for a, b_ in zip(bytes.fromhex(fin['ct']), wrap)).hex()
    ct2, tag2 = H.pair_wrap(mk, T, fin['host_id'], bytes.fromhex(K)); assert tag2 == fin['tag'], 'tag не сошёлся'
    print('привязка прошла, права:', fin['perms'])
    n = [time.time_ns() // 1000]
    def signed(path, params=None, method='GET', body=None):
        n[0] += 1
        p = dict(params or {}); p.update(d='testboard1', n=str(n[0]), a=f'{ip}:{port}')
        if body is not None: p['bh'] = hashlib.sha256(body).hexdigest()
        p['s'] = H.sign(K, path, p)
        q = '&'.join(f'{k}={quote(str(v), safe="")}' for k, v in p.items())
        c = http.client.HTTPConnection(ip, port, timeout=20)
        c.request(method, path + '?' + q, body); return c, c.getresponse()
    cc = secrets.token_hex(16)
    c, r = signed('/host/info', {'c': cc}); info = json.loads(r.read()); assert r.status == 200, info
    assert info['x'] == H.mutual(K, 'host', cc, f'{ip}:{port}'), 'взаимная проверка не сошлась'
    print('/host/info ок, взаимная проверка сошлась, proto', info['proto'], info['features'])
    c, r = signed('/host/info', {'c': cc}); 
    # повтор того же номера должен быть отвергнут
    n[0] -= 1; c, r = signed('/host/info', {'c': cc}); print('повтор номера ->', r.status, r.read()); n[0] += 1
    c, r = signed('/stream'); print('/stream ->', r.status, r.getheader('Content-Type'))
    import ctypes
    from ctypes import wintypes
    def cpu(pid):
        h = ctypes.windll.kernel32.OpenProcess(0x1000, False, pid); a=[wintypes.FILETIME() for _ in range(4)]
        ctypes.windll.kernel32.GetProcessTimes(h, *[ctypes.byref(x) for x in a]); ctypes.windll.kernel32.CloseHandle(h)
        f=lambda x: ((x.dwHighDateTime<<32)|x.dwLowDateTime)/1e7
        return f(a[2])+f(a[3])
    c0 = cpu(proc.pid); t0 = time.time(); got = b''
    while time.time() - t0 < 8:
        chunk = r.read(32768)
        if not chunk: break
        got += chunk
    print('нагрузка процесса: %.1f%% одного ядра' % ((cpu(proc.pid)-c0)/(time.time()-t0)*100))
    print('получено байт за 8 с: %d (≈%d кбит/с)' % (len(got), len(got) * 8 // 8 // 1000))
    open(os.path.join(APPDATA, 'stream.ts'), 'wb').write(got)
    r.close(); c.close()  # иначе этот зритель висел бы до тайм-аута отправки и мешал проверке остановки
    # /stream2: кадры H.264 и AAC по одному (14 байт заголовка: type, flags, длина u32, время мкс u64)
    import struct
    c2, r2 = signed('/stream2'); assert r2.status == 200 and r2.getheader('Content-Type') == 'application/x-caspian-frames', (r2.status, r2.getheader('Content-Type'))
    buf = b''; frames = []; t0 = time.time()
    while time.time() - t0 < 6:
        x = r2.read1(65536) if hasattr(r2, 'read1') else r2.read(4096)
        if not x: break
        buf += x
        while len(buf) >= 14:
            typ, fl, ln, us = struct.unpack('<BBIQ', buf[:14])
            if len(buf) < 14 + ln: break
            frames.append((typ, fl & 1, us, buf[14:14 + ln])); buf = buf[14 + ln:]
    vid = [f for f in frames if f[0] == 1]; aud = [f for f in frames if f[0] == 2]
    assert vid and vid[0][1] == 1, 'первый видеокадр должен быть ключевым'
    assert vid[0][3].startswith(b'\x00\x00\x00\x01') and aud[0][3][0] == 0xFF and (aud[0][3][1] & 0xF0) == 0xF0, 'Annex B и ADTS'
    assert all(a[2] <= b[2] for a, b in zip(vid, vid[1:])), 'время видео не убывает'
    keys = [f for f in vid if f[1]]
    print('/stream2: видеокадров %d (ключевых %d), звуковых %d, байт %d' % (len(vid), len(keys), len(aud), sum(len(f[3]) for f in frames)))
    assert len(keys) >= 3, 'ключевые кадры не реже ~1,5 с'
    r2.close(); c2.close()
    # «показать мой экран»: имитация доски на 8790 (как HostAgent/HostLink) проверяет подпись и сама открывает /stream
    seen = {'paths': [], 'bytes': 0, 'maxn': 0, 'leave': threading.Event()}
    def watch():
        c, r = signed('/stream')
        while not seen['leave'].is_set():
            chunk = r.read(32768)
            if not chunk: break
            seen['bytes'] += len(chunk)
        c.close()
    class Agent(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_GET(self):
            u = urlsplit(self.path); q = {k: v[0] for k, v in parse_qs(u.query).items()}
            s_ = q.pop('s', ''); local = '127.0.0.1:8790'
            ok = q.get('a') == local and s_ == H.sign(K, u.path, q) and int(q['n']) > seen['maxn']
            code, body = 403, b'bad sig'
            if ok:
                seen['maxn'] = int(q['n']); seen['paths'].append(u.path); code, body = 200, b'ok'
                if u.path == '/h/hello': body = json.dumps({'x': H.mutual(K, 'board', q['c'], local), 'v': seen.get('v', 2009), 'vn': '1.4.0'}).encode()
                elif u.path == '/h/update':  # как AppUpdate.kt: качает свой файл с ПК обычным GET
                    assert int(q['p']) == port and q['v'] == '10', q
                    if seen.get('v', 2009) % 1000 >= 10: body = b'current'
                    else:
                     c3 = http.client.HTTPConnection(ip, port, timeout=10); c3.request('GET', '/update/CaspianScreen-arm64.apk')
                     r3 = c3.getresponse(); seen['apk'] = (r3.status, r3.read()); c3.close(); body = b'started'
                elif u.path == '/h/cast':
                    assert int(q['p']) == port, q; seen['leave'].clear(); threading.Thread(target=watch, daemon=True).start()
                elif u.path == '/h/stop': seen['leave'].set()
                elif u.path == '/h/shot': body = b'\xff\xd8' + b'JPEG' * 50000 + b'\xff\xd9'; seen['shotw'] = q['w']  # 200 КБ: больше старого предела ответа
                elif u.path == '/h/cmd': seen['cmd'] = {k: v for k, v in q.items() if k.startswith('q')}
            self.send_response(code); self.send_header('Content-Length', str(len(body))); self.end_headers(); self.wfile.write(body)
    def cast_state(): return api('/api/cast')
    off = api('/api/cast/start', {'dev_ids': ['testboard1', 'nobody']})['results']
    assert not off[0]['ok'] and not off[1]['ok'], off
    print('доска выключена ->', off[0]['error'])
    agent = http.server.ThreadingHTTPServer(('127.0.0.1', 8790), Agent)
    threading.Thread(target=agent.serve_forever, daemon=True).start()
    row = cast_state()['devices'][0]; assert row['selectable'] and row['ip'] == '127.0.0.1', row
    res = api('/api/cast/start', {'dev_ids': ['testboard1']})['results']; assert res[0]['ok'], res
    time.sleep(3); st_ = cast_state()
    assert st_['active'] == [{'dev_id': 'testboard1', 'name': 'Тестовая доска', 'state': 'live'}] and seen['bytes'] > 0, (st_, seen)
    print('показ идёт: команды', seen['paths'], 'получено байт', seen['bytes'])
    res = api('/api/cast/stop', {'dev_id': 'testboard1'})['results']; assert res[0]['ok'], res
    time.sleep(3); st_ = cast_state(); assert st_['active'] == [] and seen['paths'][-1] == '/h/stop', (st_, seen)
    assert api('/api/host')['viewers'] == 0
    print('остановка: ок, зрителей нет')
    # обновление приложения с ПК: доска сообщает версию в /h/hello, ПК предлагает свою, доска качает APK
    upd = cast_state()['update']; assert upd == {'version': '1.4.1', 'build': 10}, upd
    res = api('/api/cast/update', {'dev_ids': ['testboard1']})['results']; assert res[0]['ok'] and 'скачивает' in res[0]['note'], res
    assert seen['apk'] == (200, APK_BYTES), 'APK пришёл не целиком'
    assert cast_state()['devices'][0]['app'] == {'v': 2009, 'vn': '1.4.0'}
    seen['v'] = 2010; seen.pop('apk')
    res = api('/api/cast/update', {'dev_ids': ['testboard1']})['results']; assert res[0]['ok'] and 'Уже стоит' in res[0]['note'] and 'apk' not in seen, res
    print('обновление: APK отдан целиком, повтор ->', res[0]['note'])
    # экран доски на ПК: снимок проходит целиком, команда уходит с приставкой q и без чужих полей
    c4 = http.client.HTTPConnection(u.hostname, u.port, timeout=30)
    c4.request('POST', '/api/board/shot', json.dumps({'dev_id': 'testboard1', 'w': 800}), {'X-Token': tok}); r4 = c4.getresponse(); shot = r4.read()
    assert r4.status == 200 and r4.getheader('Content-Type', '').startswith('image/jpeg') and len(shot) == 200004 and seen['shotw'] == '800', (r4.status, len(shot))
    res = api('/api/board/cmd', {'dev_id': 'testboard1', 'cmd': {'c': 'tap', 'x': 0.25, 'y': 0.5, 'ms': 60, 'a': 'evil'}}); assert res['ok'], res
    assert seen['cmd'] == {'qc': 'tap', 'qx': '0.25', 'qy': '0.5', 'qms': '60'}, seen['cmd']
    print('экран доски: снимок', len(shot), 'байт, команда', seen['cmd'])
    c3 = http.client.HTTPConnection(ip, port, timeout=5); c3.request('GET', '/update/../devices.json'); r3 = c3.getresponse()
    assert r3.status == 404, r3.status; r3.read(); c3.close()
    # доска приняла команду и пропала: через 20 с должна появиться причина
    seen['leave'].set()
    real = Agent.do_GET
    def deaf(self):
        seen['leave'].clear()
        if urlsplit(self.path).path == '/h/cast':
            self.send_response(200); self.send_header('Content-Length', '2'); self.end_headers(); self.wfile.write(b'ok')
        else: real(self)
    Agent.do_GET = deaf
    assert api('/api/cast/start', {'dev_ids': ['testboard1']})['results'][0]['ok']
    time.sleep(23); st_ = cast_state(); assert st_['active'] == [] and not st_['results']['testboard1']['ok'], st_
    print('не подключилась ->', st_['results']['testboard1']['error'])
    # чужое устройство на адресе доски (не знает ключ) команду показа не получает
    Agent.do_GET = lambda self: (seen['paths'].append(urlsplit(self.path).path), self.send_response(200), self.send_header('Content-Length', '12'), self.end_headers(), self.wfile.write(b'{"x":"0000"}'))
    seen['paths'].clear()
    res = api('/api/cast/start', {'dev_ids': ['testboard1']})['results']
    assert not res[0]['ok'] and seen['paths'] == ['/h/hello'], (res, seen['paths'])
    print('чужое устройство ->', res[0]['error'])
    agent.shutdown()
    # управление ПК с доски (мышь и клавиатура не трогаются: CASPIAN_CTL_DRY)
    def ctl(path, body, session='s1'):
        raw = json.dumps(dict(body, session=session)).encode()
        c, r = signed(path, {}, 'POST', raw); c.close
        return r.status, r.read()
    # управление включено сразу после привязки, и выключить его правами нельзя (галочки в Master нет)
    assert 'control' in fin['perms'], fin['perms']
    api('/api/host/perms', {'dev_id': 'testboard1', 'perms': ['view', 'audio']})
    c, r = signed('/host/info', {'c': secrets.token_hex(16)}); info = json.loads(r.read())
    assert 'control' in info['perms'] and 'control' in info['features'] and info['control_free'], info
    s_, b_ = ctl('/ctl/events', {'events': []}); assert s_ == 409, (s_, b_)
    s_, b_ = ctl('/ctl/open', {}); assert s_ == 200, (s_, b_)
    src = json.loads(b_)['source']; assert src['w'] > 0 and src['h'] > 0, b_  # размер области для касаний
    st_ = api('/api/host'); assert st_['control']['name'] == 'Тестовая доска', st_['control']
    c, r = signed('/host/info', {'c': secrets.token_hex(16)}); assert not json.loads(r.read())['control_free']
    s_, b_ = ctl('/ctl/events', {'events': [{'t': 'move', 'x': .5, 'y': .5}, {'t': 'click', 'b': 'l', 'x': .5, 'y': .5, 'n': 1}, {'t': 'key', 'vk': 'RIGHT', 'down': True}, {'t': 'key', 'vk': 'RIGHT', 'down': False}, {'t': 'zzz'}]})
    assert s_ == 200 and json.loads(b_)['applied'] == 4, (s_, b_)
    assert api('/api/host')['dry_records'] == 1 + 3 + 2, api('/api/host')['dry_records']
    s_, b_ = ctl('/ctl/events', {'events': []}, session='other'); assert s_ == 409, (s_, b_)
    print('управление: открыто, события применены (4 из 5), чужой сеанс ->', s_)
    ctl('/ctl/events', {'events': [{'t': 'key', 'vk': 'SHIFT', 'down': True}]})
    before = api('/api/host')['dry_records']
    api('/api/host/control/stop', {}); assert api('/api/host')['control'] is None
    assert api('/api/host')['dry_records'] == before + 1, 'зажатая клавиша не отпущена при «Прекратить»'
    s_, b_ = ctl('/ctl/events', {'events': []}); assert s_ == 409, (s_, b_)
    print('«Прекратить» закрывает сеанс и отпускает клавиши')
    # приём файлов убран
    c, r = signed('/files/put', {}, 'POST', b'x'); print('/files/put ->', r.status, r.read())
    # без подписи
    c = http.client.HTTPConnection(ip, port, timeout=5); c.request('GET', '/stream'); r = c.getresponse(); print('аноним /stream ->', r.status, r.read())
    print('устройства:', [(x['name'], x['online']) for x in api('/api/host')['devices']])
finally:
    proc.terminate()
