"""Loopback integration adapter. No production entry point or remote credentials."""
import http.client
import json
import secrets
import socket
import sqlite3
import threading
import time
from contextlib import closing
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).parent
CATALOG = {'pictor':'cpu', 'studio':'headless'}
PEERS = ('Ex', 'Nexus', 'Cc')


class Loopback(ThreadingHTTPServer):
    allow_reuse_address = False

    def __init__(self, address, handler):
        if address not in ('127.0.0.1', '::1'):
            raise ValueError('non-loopback')
        self.address_family = socket.AF_INET if address == '127.0.0.1' else socket.AF_INET6
        super().__init__((address, 0), handler)
        self.host = ('[::1]' if address == '::1' else address) + ':' + str(self.server_port)
        self.origin = 'http://' + self.host

    def server_bind(self):
        if self.address_family == socket.AF_INET6:
            self.socket.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 1)
        # Avoid reverse DNS in HTTPServer.server_bind.
        self.socket.bind(self.server_address)
        self.server_address = self.socket.getsockname()
        self.server_port = self.server_address[1]


class Store:
    def __init__(self, path):
        self.path = path
        with closing(sqlite3.connect(path)) as db:
            db.executescript("""
                CREATE TABLE IF NOT EXISTS drafts(service TEXT PRIMARY KEY, profile TEXT NOT NULL);
                CREATE TABLE IF NOT EXISTS reservations(op TEXT PRIMARY KEY, digest TEXT NOT NULL);
            """)

    def read(self):
        with closing(sqlite3.connect(self.path)) as db:
            return dict(db.execute('SELECT service, profile FROM drafts ORDER BY service'))

    def save(self, service, profile, tag):
        if not isinstance(service, str) or service not in CATALOG or CATALOG[service] != profile:
            return 422
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute('BEGIN IMMEDIATE')
            # Append-only draft list. Count is monotone because updates/deletes are absent.
            if tag != '"%d"' % db.execute('SELECT count(*) FROM drafts').fetchone()[0]:
                return 412
            if db.execute('SELECT 1 FROM drafts WHERE service=?', (service,)).fetchone():
                return 409
            db.execute('INSERT INTO drafts VALUES (?,?)', (service, profile))
            return 201

    def reserve_fixture(self, op, digest):
        # Fixed synthetic tenant/site. No dispatch, no invocation from the UI.
        with closing(sqlite3.connect(self.path)) as db, db:
            if db.execute('INSERT OR IGNORE INTO reservations VALUES (?,?)', (op,digest)).rowcount:
                return 'reserved'
            old = db.execute('SELECT digest FROM reservations WHERE op=?', (op,)).fetchone()[0]
            return 'reconcile' if old == digest else 'conflict'


def probe(name, port):
    # No URL, DNS, forwarding, cookies, redirects or remote response text.
    with closing(http.client.HTTPConnection('127.0.0.1', port, timeout=0.35)) as conn:
        try:
            conn.request('GET', '/health')
            res = conn.getresponse()
            if res.status in (401,403):
                return 'denied'
            if res.status != 200:
                return 'unavailable'
            body = res.read(64)
            if name == 'Cc' and body == b'Cc:sync':
                return 'sync'
            return 'ready' if body == (name + ':ready').encode() else 'invalid'
        except TimeoutError:
            return 'timeout'
        except ConnectionRefusedError:
            return 'refused'
        except (OSError, http.client.HTTPException):
            return 'unavailable'


class Worker(Loopback):
    def __init__(self, address, store, peers):
        if set(peers) != set(PEERS) or any(p.server_address[0] != '127.0.0.1' for p in peers.values()):
            raise ValueError('fixture listeners only')
        self.ports = {name:peers[name].server_port for name in PEERS}
        self.store = store
        self.guard = threading.Lock()
        self.checking = threading.Lock()
        self.codes, self.sessions = {}, {}
        self.health = {name:'unknown' for name in PEERS}
        self.observed = None
        super().__init__(address, Handler)
        self.cookie = 'cc_' + secrets.token_hex(8)

    def issue_fixture(self, role):
        if role not in ('admin','viewer'):
            raise ValueError('role')
        code = secrets.token_hex(32)
        with self.guard:
            self.codes[code] = (role,time.monotonic()+30)
        return code

    def check(self):
        if not self.checking.acquire(False):
            return 409
        try:
            with self.guard:
                self.health = {n:'checking' for n in PEERS}
                self.observed = None
            snapshot = {n:probe(n,self.ports[n]) for n in PEERS}
            with self.guard:
                self.health, self.observed = snapshot, int(time.time())
            return 200
        finally:
            self.checking.release()


def unique(pairs):
    if len(dict(pairs)) != len(pairs):
        raise ValueError('duplicate')
    return dict(pairs)


class Handler(BaseHTTPRequestHandler):
    timeout = 3
    def log_message(self, *args):
        pass

    def send_error(self, code, *args):
        self.reply(code)

    def reply(self, code, data=None, mime='application/json', **headers):
        body = data if isinstance(data,bytes) else json.dumps(data).encode()
        self.send_response(code)
        self.send_header('Content-Type',mime)
        self.send_header('Content-Length',str(len(body)))
        self.send_header('Cache-Control','no-store')
        self.send_header('X-Content-Type-Options','nosniff')
        self.send_header('Referrer-Policy','no-referrer')
        self.send_header('Content-Security-Policy',
                         "default-src 'none'; style-src 'self'; script-src 'self'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'")
        for key,value in headers.items():
            self.send_header(key,value)
        self.end_headers()
        if self.command != 'HEAD':
            self.wfile.write(body)

    def do_GET(self):
        self.handle_local(False)

    def do_POST(self):
        self.handle_local(True)

    def handle_local(self, write):
        s = self.server
        h = self.headers
        if (h.get_all('Host') != [s.host] or 'Transfer-Encoding' in h or
            any(k.lower().startswith(('forwarded','x-forwarded-')) for k in h) or
            ('Origin' in h and h.get_all('Origin') != [s.origin]) or
            h.get_all('Sec-Fetch-Site', ['none']) not in (['none'],['same-origin'])):
            return self.reply(403)
        if write:
            if (h.get_all('Origin') != [s.origin] or h.get_all('Sec-Fetch-Site') != ['same-origin']
                    or h.get_all('Content-Type') != ['application/json']):
                return self.reply(403)
            try:
                size, = h.get_all('Content-Length',[])
                if not size.isdecimal() or not 0 < int(size) <= 512:
                    raise ValueError()
                obj = json.loads(self.rfile.read(int(size)).decode(),object_pairs_hook=unique)
                if type(obj) is not dict:
                    raise ValueError()
            except (ValueError,OSError):
                return self.reply(400)
            if self.path == '/local/session':
                if set(obj) != {'code'} or type(obj['code']) is not str:
                    return self.reply(403)
                with s.guard:
                    pair = s.codes.pop(obj['code'],None)
                    if not pair or pair[1] <= time.monotonic():
                        return self.reply(403)
                    sid = secrets.token_hex(32)
                    s.sessions[sid] = (pair[0],secrets.token_hex(32),time.monotonic()+300)
                return self.reply(200, **{'Set-Cookie':f'{s.cookie}={sid}; Path=/local/; HttpOnly; SameSite=Strict; Max-Age=300'})
        cookies = [v.strip().partition('=')[2] for line in h.get_all('Cookie',[]) for v in line.split(';')
                   if v.strip().partition('=')[0] == s.cookie]
        with s.guard:
            session = s.sessions.get(cookies[0]) if len(cookies)==1 else None
        if not session or session[2] <= time.monotonic():
            return self.reply(401)
        role,csrf,_ = session
        if write:
            if role != 'admin' or h.get_all('X-CSRF') != [csrf]:
                return self.reply(403)
            if self.path == '/local/network' and hasattr(s,'panel'):
                try:
                    return self.reply(200,s.panel(obj))
                except Exception:
                    return self.reply(403)
            if self.path == '/local/probe' and not obj:
                return self.reply(s.check())
            if self.path == '/local/candidates' and set(obj)=={'serviceId','profileId'}:
                tags = h.get_all('If-Match',[])
                if len(tags)!=1:
                    return self.reply(428)
                return self.reply(s.store.save(obj['serviceId'],obj['profileId'],tags[0]))
            return self.reply(400)
        if hasattr(s,'panel') and self.path == '/local/network':
            if role != 'admin':
                return self.reply(403)
            return self.reply(200,s.panel(None),**{'X-CSRF':csrf})
        if self.path == '/local/status':
            drafts = s.store.read()
            with s.guard:
                state = dict(role=role,drafts=drafts,health=s.health,observed=s.observed)
            return self.reply(200,state,ETag='"%d"' % len(drafts),**{'X-CSRF':csrf})
        assets = {'/local/':('local.html','text/html; charset=utf-8'),
                  '/local/style.css':('style.css','text/css'), '/local/local.js':('local.js','text/javascript')}
        if hasattr(s,'panel') and role == 'admin':
            assets['/local/nodes'] = ('pair/nodes.html','text/html; charset=utf-8')
            assets['/local/nodes.js'] = ('pair/nodes.js','text/javascript')
        if self.path not in assets:
            return self.reply(404)
        file,mime = assets[self.path]
        body=(ROOT/file).read_bytes()
        if file == 'local.html' and hasattr(s,'panel') and role=='admin':
            body=body.replace(b'<main>', '<main><a href="nodes">親子接続の管理</a>'.encode())
        self.reply(200,body,mime)
