import sys, ssl, subprocess, tempfile, logging, os
from pathlib import Path
from contextlib import ExitStack
from aiohttp import WSServerHandshakeError
from playwright.async_api import async_playwright
from lab import *
from parent_transport import Parent
sys.path.insert(0,str(Path(__file__).resolve().parent.parent))
from test_http import running, Peer
from local_http import Worker, Store, Loopback, PEERS

async def denied(task):
    try:
        await task
    except (web.HTTPForbidden,WSServerHandshakeError):
        return
    raise AssertionError('expected rejection')

async def main(out,tmp):
    subprocess.run(['g++','-std=c++23','-Wall','-Wextra','-Werror','-shared','-fPIC','-I'+os.environ.get('NLOHMANN_INCLUDE','/usr/include'),
                    'gate.cpp','-o',tmp/'gate.so'],check=True)
    subprocess.run(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-keyout',tmp/'key','-out',tmp/'cert',
                    '-days','1','-subj','/CN=fixture','-addext','subjectAltName=IP:127.0.0.1'],stderr=subprocess.DEVNULL,check=True)
    tls=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.load_cert_chain(tmp/'cert',tmp/'key')
    (tmp/'key').unlink()
    trust=ssl.create_default_context(cafile=str(tmp/'cert'))
    h=HQ()
    hr,hurl=await endpoint(h.app,tls)
    par=Parent(tmp/'parent.db',hurl,h.key.public_key(),trust)
    pr,base=await endpoint(par.app,tls)
    def child(name):
        return Child(tmp/(name+'.db'),base,hurl,trust,tmp/'gate.so')
    a,b,c=child('a'),child('b'),child('c')
    loop=asyncio.get_running_loop()
    links=[h.invite(base,'aki','local'),h.invite(base,'ren','cloud')]
    needles=[x.split('token=')[1] for x in links]
    def panel(worker,idx):
        async def act(obj):
            if obj is not None:
                require(set(obj)=={'op','node'})
                if worker:
                    require(obj=={'op':'pair','node':''})
                    link=links[idx]
                    links[idx]=''
                    await worker.pair(link)
                    assert await worker.connect()==[]
                else:
                    n=obj['node']
                    require(n in {x['node'] for x in par.listing()})
                    if obj['op']=='send':
                        await par.dispatch(n,uid())
                    elif obj['op']=='remove':
                        par.conn.execute('update nodes set revoked=1 where id=?',(n,))
                        h.revoked.add(n)
                        if par.live.get(n):
                            await par.live[n].close()
                    else:
                        require(False)
            if worker:
                return dict(parent=False,rows=[dict(worker.node or {},state='online' if worker.ws and not worker.ws.closed else worker.state,
                            work=worker.state if worker.state in ('hold','verified','pending') else '')])
            return dict(parent=True,rows=par.listing())
        return lambda obj:asyncio.run_coroutine_threadsafe(act(obj),loop).result(5)

    try:
        with ExitStack() as stack:
            peers={n:stack.enter_context(running(Loopback('127.0.0.1',Peer))) for n in PEERS}
            async with async_playwright() as pw:
                browser=await pw.chromium.launch(executable_path='/usr/bin/chromium',headless=True)
                pages=[]
                for i,w in enumerate([a,b,None]):
                    s=stack.enter_context(running(Worker('127.0.0.1',Store(tmp/f'ui{i}.db'),peers)))
                    s.panel=panel(w,i)
                    ctx=await browser.new_context(viewport={'width':1120,'height':790})
                    async def route(r,request,origin=s.origin):
                        if r.request.url.startswith(origin+'/local/'):
                            await r.continue_()
                        else:
                            await r.abort()
                    await ctx.route('**/*',route)
                    res=await ctx.request.post(s.origin+'/local/session',data={'code':s.issue_fixture('admin')},
                          headers={'Origin':s.origin,'Sec-Fetch-Site':'same-origin'})
                    assert res.status==200
                    page=await ctx.new_page()
                    page.set_default_timeout(4000)
                    await page.goto(s.origin+'/local/')
                    await page.click('a[href=nodes]')
                    if w:
                        await page.click('text=受け取った登録リンクを使用')
                        await page.wait_for_selector('text=接続中')
                    pages.append(page)
                ui,other,parent=pages
                await parent.wait_for_selector('text=aki')
                assert len(par.live)==2
                print('PASS browser registration through authenticated /local/, 2 WSS nodes')
                n=a.node['node']
                needles.extend([a.access,b.access])
                await denied(c.pair(base+'/pair#id='+verify(h.key.public_key(),needles[0],'parent')['reg']+'&token='+needles[0]))
                await denied(c.pair(h.invite(base,'foreign','local',org='wrong')))
                await denied(c.pair(h.invite(base,'expired','local',ttl=-1)))
                await denied(c.pair(h.invite(base,'x','local').replace('/pair#','/pair?')))
                c.node,c.access=a.node,a.access
                await denied(c.connect())
                c.access=h.sign(dict(a.node,scope='connect'),'worker',-1)
                await denied(c.short())
                print('PASS replay, foreign org, expired invite/session, query, duplicate WSS rejected')
                # Only the issuer is down. Established control channels remain alive.
                h.off=True
                start=time.monotonic()
                await parent.locator('section').filter(has_text='aki').locator('button').first.click()
                packet=await a.ws.receive(timeout=2)
                print('WSS browser click to delivery ms',round((time.monotonic()-start)*1000,1),'payload bytes',len(packet.data.encode()))
                msg=json.loads(packet.data)[0]
                d=a.receive(msg)
                print('delivery',d['runId'],'target',n)
                for bad in [dict(msg,revision=0),dict(msg,owner='ren'),dict(msg,org='x'),dict(msg,scope='other'),dict(msg,hash='x'),dict(msg,secret='bad')]:
                    try:a.receive(bad)
                    except web.HTTPForbidden:continue
                    raise AssertionError()
                try:b.receive(msg)
                except web.HTTPForbidden:pass
                else:raise AssertionError()
                h.approved[d['runId']]=dict(d,audience='fixture-service')
                await a.step(d,'inspect')
                await a.report(d)
                assert not h.issued and not a.starts and a.state=='hold' and len(par.live)==2
                for page,name in [(parent,'parent'),(ui,'child')]:
                    await page.click('#refresh')
                    await page.wait_for_selector('text=本社の実行資格待ち')
                    assert '接続中' in await page.inner_text('body')
                    await page.screenshot(path=out/(name+'.png'),full_page=True)
                print('PASS HQ issuance 503 only, 2 connected, parent/child hold, starts=0; altered revision/hash/owner/org/node/scope rejected')
                # Recreate inbox after losing ACK.
                await a.close()
                a.conn.close()
                a.conn=db(tmp/'a.db','')
                await asyncio.sleep(.05)
                assert (await a.connect())[0]==msg
                a.receive(msg)
                assert a.conn.execute('select count(*) from inbox').fetchone()==(1,)
                await a.ws.send_json({'ack':d['runId']})
                assert await a.ws.receive_json(timeout=2)==[]
                h.off=False
                await a.step(d,'inspect')
                assert len(a.starts)==1 and a.starts[0][1]==0
                await a.step(d,'inspect')
                assert a.state=='reconcile' and len(h.audit)==1
                await a.step(d,'verify')
                assert len(h.used)==2 and len(a.starts)==1
                await a.report(d)
                print('PASS lost ACK recovered same run, HQ restored, 2 steps, fixed no-op pid/exit',a.starts[0])
                # Declared outage: use immediate GET with ETag. Reopen WSS to catch unacked holes.
                await b.ws.ping(b'heartbeat')
                # aiohttp autoping handles PONGs during reads. App heartbeat also refreshes the lease.
                await b.ws.send_json({'heartbeat':True})
                assert await b.ws.receive_json(timeout=2)==[]
                await par.live[b.node['node']].close()
                await b.ws.receive(timeout=2)
                await asyncio.sleep(.04)
                for status in (200,304,429):
                    par.rate_limit=(status==429)
                    t=time.monotonic()
                    code,size,_=await b.recover() if status==200 else await b.short()
                    if status==429: assert b.next_delay>=1
                    else: assert b.next_delay>=13
                    assert code==status
                    print('GET',code,'body bytes',size,'ms',round(1000*(time.monotonic()-t),2))
                par.rate_limit=False
                await asyncio.sleep(b.next_delay)
                d2=await par.dispatch(b.node['node'],uid())
                clone=Parent(tmp/'parent.db',hurl,h.key.public_key(),trust)
                assert clone.queue(b.node['node'])[0]['runId']==d2['runId'] and not clone.queue(n)
                clone.conn.close()
                assert await par.dispatch(b.node['node'],d2['runId'])==d2
                t=time.monotonic()
                code,size,items=await b.short()
                assert code==200 and len(items)==1
                print('GET',code,'body bytes',size,'ms',round(1000*(time.monotonic()-t),2))
                assert 0.9<=delay(True)<=1.1 and delay(False)>10 and delay(True,4,90)==90
                assert 0.9<=b.next_delay<=1.1
                await asyncio.sleep(b.next_delay)
                assert await b.connect()==items
                b.receive(items[0])
                await b.ws.send_json({'ack':d2['runId']})
                assert await b.ws.receive_json(timeout=2)==[]
                await b.step(d2,'inspect')
                assert b.state=='hold' and not b.starts
                req=dict(d2,audience='fixture-service',stepId='inspect')
                h.approved[d2['runId']]=dict(d2,audience='fixture-service')
                await denied(post(hurl+'/grant',trust,req,a.access))
                await denied(post(hurl+'/grant',trust,dict(req,scope='bad'),b.access))
                old=await post(hurl+'/grant',trust,req,b.access)
                needles.append(old['grant'])
                h.shift+=16
                await denied(post(hurl+'/consume',trust,old,b.access))
                await b.step(d2,'inspect')
                assert len(b.starts)==1 and len(h.used)==3
                h.shift+=16
                await b.step(d2,'inspect')
                assert len(b.starts)==1
                assert b.state=='reconcile' and len(h.audit)==4
                print('PASS expiry after start -> reconcile, HQ logical issuances',len(h.audit),'used',len(h.used))
                del h.approved[d2['runId']]
                await b.step(d2,'verify')
                assert b.state=='hold'
                print('PASS offline queue -> short GET -> WSS ACK; no approval, foreign grant, expiry, cancellation denied; second run',d2['runId'],'pid/exit',b.starts[0])
                await b.close()
                await asyncio.sleep(.04)
                await denied(post(base+'/ack',trust,{'ack':d['runId']},b.access))
                assert await post(base+'/ack',trust,{'ack':d2['runId']},b.access)=={'accepted':True}
                await parent.locator('section').filter(has_text='ren').locator('button').last.click()
                await parent.wait_for_selector('text=解除済み')
                await denied(b.short())
                await denied(par.dispatch(b.node['node'],uid()))
                for page in pages:
                    dom=await page.content()
                    assert all(t not in dom and t not in page.url for t in needles)
                await browser.close()
                print('PASS parent removal, revoked transport and dispatch refused')
        for path in tmp.glob('*.db*'):
            data=path.read_bytes()
            assert not any(t.encode() in data for t in needles) and b'eyJ' not in data
        print('PASS no sampled credentials in DOM, current URL or SQLite; no JWT prefix in DB')
    finally:
        for w in [a,b,c]:
            await w.close()
            w.conn.close()
        await pr.cleanup()
        await hr.cleanup()
        par.conn.close()

if __name__=='__main__':
    os.umask(0o077)
    out=Path(sys.argv[1])
    out.mkdir()
    with tempfile.TemporaryDirectory() as tmp:
        asyncio.run(main(out,Path(tmp)))
    print('PASS test listeners closed; ephemeral TLS material removed')
