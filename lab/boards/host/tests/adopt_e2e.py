"""Привязка по ключу Veyon (PROTOCOL.md §5а) от начала до конца: настоящий caspian-host.exe и ненастоящая доска на
127.0.0.5:8790 с той же логикой, что Adopt.kt (подпись проверяет openssl).
Запуск: python adopt_e2e.py <пустая папка> <caspian-host.exe>  (нужен openssl в PATH, порт 8790 на 127.0.0.5 свободен)
Проверяет: доска без ключа - понятный отказ; чужой ключ на доске - отказ; верный - привязана, и подписанные запросы ПК
(/h/hello, /h/state) доска принимает с выведенным K."""
import sys, os, time, json, hmac, hashlib, secrets, subprocess, threading, http.client, http.server
from urllib.parse import urlsplit, parse_qs

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'pc'))
import host as H

WORK, EXE = sys.argv[1], sys.argv[2]
os.makedirs(WORK, exist_ok=True)
BOARD = '127.0.0.5'


def openssl(*args):
    subprocess.run(['openssl', *args], check=True, capture_output=True)


for name in ('right', 'wrong'):
    openssl('genpkey', '-algorithm', 'RSA', '-pkeyopt', 'rsa_keygen_bits:2048', '-out', os.path.join(WORK, f'{name}-priv.pem'))
    openssl('pkey', '-in', os.path.join(WORK, f'{name}-priv.pem'), '-pubout', '-out', os.path.join(WORK, f'{name}-pub.pem'))

state = {'trust': None, 'pending': {}, 'K': None, 'host': None, 'hello': 0, 'state': 0}


def verify(pub, data, sig):
    d, s = os.path.join(WORK, 'data.bin'), os.path.join(WORK, 'sig.bin')
    open(d, 'wb').write(data)
    open(s, 'wb').write(sig)
    return subprocess.run(['openssl', 'dgst', '-sha256', '-verify', pub, '-signature', s, d], capture_output=True).returncode == 0


class Board(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def reply(self, code, body, kind='text/plain'):
        b = body.encode() if isinstance(body, str) else body
        self.send_response(code)
        self.send_header('Content-Type', kind)
        self.send_header('Content-Length', str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def do_GET(self):
        u = urlsplit(self.path)
        if u.path == '/h/adopt/begin':
            if not state['trust']:
                return self.reply(403, 'no key')
            nonce = secrets.token_hex(16)
            x, B = H.dh_keypair()
            state['pending'][nonce] = (x, B)
            return self.reply(200, json.dumps({'nonce': nonce, 'B': B, 'dev_id': 'adopt1', 'name': 'Доска тест', 'model': 'Fake', 'app': '1.6.0'}), 'application/json')
        if u.path in ('/h/hello', '/h/state'):
            p = H.parse_query(u.query)
            if not state['K'] or p.get('h') != state['host'] or not hmac.compare_digest(H.sign(state['K'], u.path, p), p.get('s', '')):
                return self.reply(403, 'bad sig')
            if u.path == '/h/hello':
                state['hello'] += 1
                return self.reply(200, json.dumps({'x': H.mutual(state['K'], 'board', p['c'], p['a']), 'v': 2021, 'vn': '1.6.0'}), 'application/json')
            state['state'] += 1
            return self.reply(200, json.dumps({'control': True, 'capture': False}), 'application/json')
        self.reply(404, 'not found')

    def do_POST(self):
        if urlsplit(self.path).path != '/h/adopt':
            return self.reply(404, 'not found')
        j = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        x_B = state['pending'].pop(j['nonce'], None)
        if not x_B:
            return self.reply(403, 'bad nonce')
        x, B = x_B
        T = f"caspian-adopt-v1\n{j['nonce']}\n{j['A']}\n{B}\n{j['host_id']}\n{j['host_name']}\n{j['port']}\n{BOARD}:8790"
        import base64
        if not verify(state['trust'], T.encode('utf-8'), base64.b64decode(j['sig'])):
            return self.reply(403, 'bad sig')
        S = H.dh_secret(x, j['A'])
        K = hmac.new(S, ('caspian-adopt-k|' + T).encode('utf-8'), hashlib.sha256).hexdigest()
        state['K'], state['host'] = K, j['host_id']
        proof = hmac.new(K.encode(), ('caspian-adopt-board|' + T).encode('utf-8'), hashlib.sha256).hexdigest()
        self.reply(200, json.dumps({'proof': proof}), 'application/json')


server = http.server.ThreadingHTTPServer((BOARD, 8790), Board)
threading.Thread(target=server.serve_forever, daemon=True).start()

appdata = os.path.join(WORK, 'appdata')
os.makedirs(appdata, exist_ok=True)
env = dict(os.environ, APPDATA=appdata, CASPIAN_SHARED_DIR='-', CASPIAN_CTL_DRY='1', CASPIAN_ADOPT_KEY=os.path.join(WORK, 'right-priv.pem'))
proc = subprocess.Popen([EXE, '--port', '9300', '--udp', '41297'], env=env)
bad = 0


def check(ok, what):
    global bad
    print(('ok   ' if ok else 'FAIL ') + what)
    bad += 0 if ok else 1


try:
    url = os.path.join(appdata, 'CaspianScreen', 'window.url')
    for _ in range(100):
        if os.path.exists(url):
            break
        time.sleep(0.1)
    u = urlsplit(open(url).read().strip())
    tok = parse_qs(u.query)['t'][0]

    def api(path, body=None):
        c = http.client.HTTPConnection(u.hostname, u.port, timeout=60)
        c.request('POST' if body is not None else 'GET', path, json.dumps(body) if body is not None else None, {'X-Token': tok})
        return json.loads(c.getresponse().read() or b'{}')

    check(api('/api/board/adoptkey', {}).get('available') is True, 'ПК видит свой закрытый ключ')
    r = api('/api/board/adopt', {'ip': BOARD})
    check(not r.get('ok') and 'не загружен ключ' in r.get('error', ''), 'доска без ключа: понятный отказ (%s)' % r.get('error'))
    state['trust'] = os.path.join(WORK, 'wrong-pub.pem')
    r = api('/api/board/adopt', {'ip': BOARD})
    check(not r.get('ok') and 'не подходит' in r.get('error', ''), 'чужой ключ на доске: отказ (%s)' % r.get('error'))
    check(not any(d['dev_id'] == 'adopt1' for d in api('/api/cast').get('devices', [])), 'после отказа доска не привязана')
    state['trust'] = os.path.join(WORK, 'right-pub.pem')
    r = api('/api/board/adopt', {'ip': BOARD})
    check(r.get('ok') is True and r.get('dev_id') == 'adopt1', 'верный ключ: доска привязана (%s)' % r)
    devs = {d['dev_id']: d for d in api('/api/cast').get('devices', [])}
    check('adopt1' in devs and devs['adopt1'].get('name') == 'Доска тест', 'доска в списке ПК под своим именем')
    s = api('/api/board/state', {'dev_id': 'adopt1'})
    check(s.get('ok') is not False and state['hello'] >= 1 and state['state'] >= 1, 'подписанные /h/hello и /h/state приняты доской (%s)' % s)
finally:
    proc.terminate()
    proc.wait(10)
    server.shutdown()
print('ошибок:', bad)
sys.exit(1 if bad else 0)
