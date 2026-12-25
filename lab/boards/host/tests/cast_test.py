"""Окно Master «Показать мой экран» против настоящего caspian-host и имитации доски.
Запуск: python cast_test.py <пустая папка> <caspian-host.exe> <копия Veyon>\mapcheck.exe
Копия Veyon — как для других режимов mapcheck (lab/README.md), плюс platforms\qoffscreen.dll из Qt.
Порты 9100/UDP 41299 — работающий CaspianScreen не задевается; 8790 (агент доски) должен быть свободен."""
import http.client, http.server, json, os, subprocess, sys, threading, time
from urllib.parse import parse_qs, urlsplit, quote

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'pc'))
import host as H

work, exe, mapcheck = sys.argv[1:4]
appdata = os.path.join(work, 'appdata'); shots = os.path.join(work, 'shots'); settings = os.path.join(work, 'settings')
data = os.path.join(appdata, 'CaspianScreen')
for d in (data, shots, settings):
    os.makedirs(d, exist_ok=True)
K = 'ab' * 32
json.dump({'board1': {'name': 'Кабинет 605', 'room': '', 'model': 'test', 'app': '1', 'key': K, 'perms': ['view', 'audio'],
                      'blocked': False, 'created': time.time(), 'last_seen': time.time(), 'last_ip': '127.0.0.1', 'maxn': 0,
                      'temp': False, 'expires': None}}, open(os.path.join(data, 'devices.json'), 'w', encoding='utf-8'))
log = []
stop = threading.Event()


def watch(port):
    stop.clear()
    n = time.time_ns() // 1000
    p = {'d': 'board1', 'n': str(n), 'a': f'127.0.0.1:{port}'}
    p['s'] = H.sign(K, '/stream', p)
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=20)
    c.request('GET', '/stream?' + '&'.join(f'{k}={quote(v, safe="")}' for k, v in p.items()))
    r = c.getresponse()
    log.append(('stream', r.status))
    while not stop.is_set() and r.read(32768):
        pass
    r.close(); c.close()


class Agent(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        u = urlsplit(self.path); q = {k: v[0] for k, v in parse_qs(u.query).items()}
        s = q.pop('s', '')
        code, body = 403, b'bad sig'
        if q.get('a') == '127.0.0.1:8790' and s == H.sign(K, u.path, q):
            log.append((u.path, 200)); code, body = 200, b'ok'
            if u.path == '/h/hello':
                body = json.dumps({'x': H.mutual(K, 'board', q['c'], q['a'])}).encode()
            elif u.path == '/h/cast':
                threading.Thread(target=watch, args=(int(q['p']),), daemon=True).start()
            elif u.path == '/h/stop':
                stop.set()
        self.send_response(code); self.send_header('Content-Length', str(len(body))); self.end_headers(); self.wfile.write(body)


agent = http.server.ThreadingHTTPServer(('127.0.0.1', 8790), Agent)
threading.Thread(target=agent.serve_forever, daemon=True).start()


def switch_off():  # mapcheck просит «выключить доску», чтобы посмотреть на сообщение об ошибке
    while not os.path.exists(os.path.join(shots, 'agent-off')):
        time.sleep(0.1)
    agent.shutdown(); agent.server_close()


if os.path.exists(os.path.join(shots, 'agent-off')):
    os.remove(os.path.join(shots, 'agent-off'))
threading.Thread(target=switch_off, daemon=True).start()
env = dict(os.environ, APPDATA=appdata, CASPIAN_SHARED_DIR='-', PATH=os.path.dirname(mapcheck) + os.pathsep + os.environ['PATH'])
server = subprocess.Popen([exe, '--port', '9100', '--udp', '41299'], env=env)
try:
    for _ in range(50):
        if os.path.exists(os.path.join(data, 'window.url')):
            break
        time.sleep(0.1)
    env.update(QT_QPA_PLATFORM='offscreen', MAPCHECK_CAST_APPDATA=appdata, QT_QPA_FONTDIR=r'C:\Windows\Fonts')
    err = open(os.path.join(work, "mapcheck.log"), "wb")
    code = subprocess.run([mapcheck, "cast", settings, "-", shots], env=env, timeout=150, stdout=err, stderr=err).returncode
    print('mapcheck cast:', code, 'обмен с доской:', log)
finally:
    server.terminate()
sys.exit(code)
