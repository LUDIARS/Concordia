from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager, ExitStack
import tempfile
import sys
from playwright.sync_api import sync_playwright
from local_http import (probe, Worker, Store, Loopback, BaseHTTPRequestHandler, Path, PEERS,
                        http, json, time, threading, closing, socket)


class Peer(BaseHTTPRequestHandler):
    def log_message(self,*args):
        pass
    def do_GET(self):
        s = self.server
        if self.path != '/health' or 'Cookie' in self.headers or 'Authorization' in self.headers:
            s.unsafe = True
        s.calls += 1
        mode = s.mode
        if mode == 'timeout':
            time.sleep(0.55)
            return
        self.send_response({'denied':403,'redirect':302}.get(mode,200))
        if mode == 'redirect':
            self.send_header('Location','/unexpected')
        self.end_headers()
        self.wfile.write((s.name + ':' + mode).encode())


@contextmanager
def running(server):
    thread = threading.Thread(target=server.serve_forever,args=(0.03,))
    thread.start()
    try:
        yield server
    finally:
        server.shutdown()
        thread.join()
        server.server_close()
        assert server.socket.fileno() == -1


def call(s,path='status',cookie='',body=None,headers=None):
    h = {'Cookie':cookie}
    if body is not None:
        h.update(origin=s.origin,**{'Content-Type':'application/json','Sec-Fetch-Site':'same-origin'})
    h.update(headers or {})
    with closing(http.client.HTTPConnection(*s.server_address[:2],timeout=4)) as c:
        c.request('POST' if body is not None else 'GET','/local/'+path,
                  json.dumps(body) if body is not None else None,h)
        r = c.getresponse()
        data = r.read()
        assert all(not token or token.encode() not in data for token in (cookie,h.get('X-CSRF'),(body or {}).get('code')))
        return r.status,r.headers,json.loads(data) if r.status < 300 else None


def login(s,role):
    body = dict(code=s.issue_fixture(role))
    code,h,_ = call(s,'session',body=body)
    assert code==200 and call(s,'session',body=body)[0]==403
    cookie = h['Set-Cookie'].split(';')[0]
    code,h,d = call(s,cookie=cookie)
    assert code==200 and d['role']==role
    return cookie,{'X-CSRF':h['X-CSRF'],'If-Match':h['ETag']}


def browser(s,root):
    with sync_playwright() as p:
        b = p.chromium.launch(executable_path='/usr/bin/chromium',headless=True)
        for role in ('admin','viewer'):
            ctx = b.new_context(viewport={'width':1120,'height':850})
            errors = []
            def route(r):
                if r.request.url.startswith(s.origin+'/local/'):
                    r.continue_()
                else:
                    errors.append('unexpected destination')
                    r.abort()
            ctx.route('**/*',route)
            resp = ctx.request.post(s.origin+'/local/session',data={'code':s.issue_fixture(role)},
                        headers={'Origin':s.origin,'Sec-Fetch-Site':'same-origin'})
            assert resp.status==200
            page = ctx.new_page()
            page.on('pageerror',lambda err:errors.append(str(err)))
            page.set_default_timeout(4000)
            page.goto(s.origin+'/local/')
            page.wait_for_selector('#role:not(:empty)')
            if role=='admin':
                page.click('#check')
                page.wait_for_function("document.querySelector('#Cc').textContent==='接続済み'")
                page.select_option('#service','studio')
                page.select_option('#profile','headless')
                page.click('#save')
                page.wait_for_selector('li:nth-child(2)')
                page.reload()
                page.wait_for_selector('li:nth-child(2)')
                page.screenshot(path=root/'loopback.png',full_page=True)
            else:
                assert page.locator('li').count()==2 and page.is_disabled('#save') and page.is_disabled('#check')
            assert not errors and not page.evaluate('document.cookie')
            ctx.close()
        b.close()
    print('PASS Chromium HTTP admin probe + save + reload, viewer read-only, HttpOnly')


def test(root,db):
    for host in ('::','0.0.0.0','::ffff:127.0.0.1','192.0.2.1','localhost'):
        try:
            Loopback(host,Peer)
        except ValueError:
            continue
        raise AssertionError('unsafe bind')
    print('PASS bind policy rejected 5 non-canonical addresses before socket creation')
    with ExitStack() as stack:
        peers = {}
        for name in PEERS:
            peer = stack.enter_context(running(Loopback('127.0.0.1',Peer)))
            peer.name,peer.mode,peer.calls,peer.unsafe = name,'ready',0,False
            peers[name] = peer
        # Reserve a dedicated test port with no listener. Only our own socket can take it live.
        with closing(socket.socket()) as held:
            held.bind(('127.0.0.1',0))
            assert probe('Ex',held.getsockname()[1])=='refused'
            print('PASS Ex TCP refusal from owned non-listening socket')
        with running(Worker('::1',Store(db),peers)) as v6:
            assert v6.socket.getsockopt(socket.IPPROTO_IPV6,socket.IPV6_V6ONLY)==1
            user,h = login(v6,'admin')
            assert call(v6,'probe',user,{},h)[0]==200
            print('PASS HTTP',v6.host,'V6ONLY authenticated probe')
        with running(Worker('127.0.0.1',Store(db),peers)) as s:
            assert call(s,cookie=user)[0]==401
            print('PASS HTTP',s.host,'cross-listener session rejected')
            assert call(s)[0]==401 and call(s,headers={'Host':'untrusted.invalid'})[0]==403
            assert call(s,'session',body={'code':'bad','role':'admin'})[0]==403
            user,h = login(s,'admin')
            viewer,vh = login(s,'viewer')
            assert call(s,cookie=user)[2]['drafts']=={}
            assert call(s,'probe',viewer,{},vh)[0]==403
            assert call(s,'candidates',viewer,{},vh)[0]==403
            for override in [{'origin':'null'},{'origin':'http://other.invalid'},{'Sec-Fetch-Site':'cross-site'},
                             {'X-CSRF':vh['X-CSRF']},{'X-Forwarded-Host':s.host},{'Host':'localhost'}]:
                assert call(s,'probe',user,{},h|override)[0]==403
            assert call(s,'probe',user,{})[0]==403
            assert call(s,'probe',user,{'url':'forbidden'},h)[0]==400
            assert call(s,'start',user,{},h)[0]==400
            assert all(p.calls==1 for p in peers.values())
            print('PASS unauthenticated, role injection, viewer mutations, Host/Origin/CSRF/forwarding, arbitrary target, start denied')
            def check(name,mode,expected):
                peers[name].mode = mode
                t = time.monotonic()
                assert call(s,'probe',user,{},h)[0]==200
                observed = call(s,cookie=viewer)[2]['health'][name]
                assert observed==expected
                print('PASS GET /health',name,observed,round((time.monotonic()-t)*1000),'ms for group')
            check('Ex','timeout','timeout')
            check('Ex','ready','ready')
            check('Nexus','denied','denied')
            check('Nexus','ready','ready')
            check('Cc','redirect','unavailable')
            check('Cc','sync','sync')
            check('Cc','ready','ready')
            for service,profile in [('unknown','cpu'),('studio','gpu'),('studio','cpu')]:
                assert call(s,'candidates',user,dict(serviceId=service,profileId=profile),h)[0]==422
            candidate = dict(serviceId='pictor',profileId='cpu')
            assert call(s,'candidates',user,candidate,{'X-CSRF':h['X-CSRF']})[0]==428
            with ThreadPoolExecutor(2) as pool:
                results = list(pool.map(lambda _:call(s,'candidates',user,candidate,h)[0],range(2)))
                assert sorted(results)==[201,412]
                assert sorted(pool.map(lambda _:s.store.reserve_fixture('task1','a'),range(2)))==['reconcile','reserved']
            assert call(s,'candidates',user,candidate,h|{'If-Match':'"1"'})[0]==409
            print('PASS catalog, unsupported profiles, If-Match, concurrent CAS 201/412, duplicate 409, synthetic reservations 1/2')
            browser(s,root)
            key = user.split('=')[1]
            with s.guard:
                s.sessions[key] = ('admin',h['X-CSRF'],0)
            assert call(s,cookie=user)[0]==401
        with running(Worker('127.0.0.1',Store(db),peers)) as new:
            assert call(new,cookie=viewer)[0]==401
            fresh,_ = login(new,'viewer')
            d = call(new,cookie=fresh)[2]
            assert d['drafts']=={'pictor':'cpu','studio':'headless'} and set(d['health'].values())=={'unknown'}
            assert new.store.reserve_fixture('task1','a')=='reconcile'
            assert new.store.reserve_fixture('task1','b')=='conflict'
            print('PASS expired auth, listener recreation + SQLite reload, no stale health, reservation replay/changed payload denied')
        assert all(not p.unsafe for p in peers.values())
        print('PASS mock calls', {k:v.calls for k,v in peers.items()},'no credential transfer')

if __name__=='__main__':
    root = Path(sys.argv[1])
    root.mkdir()
    with tempfile.TemporaryDirectory() as tmp:
        test(root,Path(tmp)/'local.sqlite')
    print('PASS all fixture listeners closed, temporary DB removed')
