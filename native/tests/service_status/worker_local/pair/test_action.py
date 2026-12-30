"""Offline integration, HTTPS plus actual WSS. No product credentials or provider network."""
import asyncio
import hashlib
import json
import ssl
import subprocess
import sys
import os
import tempfile
from pathlib import Path

from aiohttp import ClientSession, WSMsgType, ClientConnectorCertificateError
from action_api import ActionAPI
from action_ws import COMMAND, SUBSCRIBE, ACK, PROTO, Codec
from lab import HQ, endpoint, post, uid
from parent_transport import Parent


class NoOp:
    def __init__(self,success):
        self.runs=set()
        self.success=success

    def accept(self,run,view):
        assert run not in self.runs
        self.runs.add(run)
        if view=='summary':
            raise TimeoutError()
        return True

    def observe(self,run):
        return 'Succeeded' if run in self.runs and self.success else 'Unknown'

    def result(self,run):
        assert run in self.runs
        return self.success


def contexts(tmp):
    key,cert=tmp/'key',tmp/'cert'
    subprocess.run(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-keyout',key,'-out',cert,
                    '-days','1','-subj','/CN=fixture','-addext','subjectAltName=IP:127.0.0.1'],
                    stderr=subprocess.DEVNULL,check=True)
    server=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    server.load_cert_chain(cert,key)
    server.load_verify_locations(cafile=str(cert))
    server.verify_mode=ssl.CERT_REQUIRED
    client=ssl.create_default_context(cafile=str(cert))
    client.load_cert_chain(cert,key)
    key.unlink()
    return server,client,hashlib.sha256(ssl.PEM_cert_to_DER_cert(cert.read_text())).hexdigest()


async def main(tmp,out):
    tls,trust,edge=contexts(tmp)
    codec=Codec(os.environ['FRAME_LIB'])
    hq=HQ()
    hr,hurl=await endpoint(hq.app,tls)
    parent=Parent(tmp/'action.db',hurl,hq.key.public_key(),trust)
    link=hq.invite('https://local.invalid','aki','lab')
    info=await post(hurl+'/exchange',trust,dict(x.split('=') for x in link.split('#')[1].split('&')))
    node=info['node']
    parent.conn.execute('insert into nodes(id,info,seen) values(?,?,0)',(node['node'],json.dumps(node)))
    target=dict(org='demo',subject='aki',verified=True,node=node['node'],generation=1,actions=['muse-status','grok-status'])
    adapters={'muse':NoOp(True),'grok':NoOp(False)}
    api=ActionAPI(parent,{'desk-1':target},hurl,trust,edge,adapters,codec)
    runner,url=await endpoint(api.app,tls)
    path='/desk-1/muse-status'
    key=uid()
    primary,second=uid(),uid()
    body=dict(revision=1,view='health')
    ray='0123456789abcdef-NRT'
    def headers(read=False,cmd='muse-status',**options):
        claims=dict(consumer=primary,org='demo',sub='aki',scope='action.read' if read else 'action.submit',target='desk-1',route=cmd)
        claims.update(options)
        return {'Authorization':'Bearer '+hq.sign(claims,'cc-action',60),'Host':'cc.ai-run-do.com','Cf-Ray':ray}
    async def receive(ws):
        msg=await ws.receive(timeout=2)
        assert msg.type==WSMsgType.BINARY,msg.type
        return codec.decode(msg.data)
    async def send(ws,i,op,params):
        await ws.send_bytes(codec.encode(1,i,True,params,op))
    async def closed(ws):
        msg=await ws.receive(timeout=2)
        assert msg.type in (WSMsgType.CLOSE,WSMsgType.CLOSED,WSMsgType.ERROR),msg.type
    async def quiet(ws):
        try:
            await ws.receive(timeout=.12)
            raise AssertionError('unexpected payload')
        except asyncio.TimeoutError:
            pass
    try:
        async with ClientSession() as client:
            async def socket(read=False,cmd='muse-status',consumer=primary):
                return await client.ws_connect('wss'+url[5:]+'/desk-1/'+cmd,ssl=trust,headers=headers(read,cmd,consumer=consumer),
                                               protocols=(PROTO,),compress=0)
            async def http(expected,route=path,h=None,b=body,k=key,method='POST'):
                h=headers() if h is None else h
                if k:
                    h['Idempotency-Key']=k
                async with client.request(method,url+route,headers=h,ssl=trust,json=b,allow_redirects=False) as r:
                    assert r.status==expected,(expected,r.status)
                    return (await r.json() if r.status!=304 else {}),r.headers
            api.edge_sha='invalid'
            await http(403,h=headers())
            api.edge_sha=edge
            await http(401,h={'Host':'cc.ai-run-do.com','Cf-Ray':ray})
            await http(403,h=headers(sub='ren'))
            await http(403,h=headers(org='other'))
            await http(403,h=headers(target='other'))
            await http(403,h=headers(read=True))
            await http(403,h=headers(cmd='grok-status'))
            await http(405,method='GET',b=None)
            await http(404,route=path+'?x=1')
            await http(403,route='/desk-1/free')
            await http(422,b=dict(body,instruction='forbidden-text'))
            await http(422,b=dict(body,revision=True))
            await http(422,b=dict(body,revision=2))
            await http(413,b=dict(body,view='A'*300))
            target['verified']=False
            await http(403)
            target['verified']=True
            print('PASS HTTP policy: missing identity, forged Ray alone, subject/org/route/scope/target, query, schema, unknown action, size, inactive target')
            ws=await socket()
            assert not parent.conn.execute('select count(*) from action_jobs').fetchone()[0]
            await send(ws,1,COMMAND,dict(key=key,body=body))
            k,i,end,_,snapshot=await receive(ws)
            assert (k,i,end)==(2,1,0) and snapshot['status']=='Pending'
            run=snapshot['runId']
            assert (await receive(ws))[4]['eventSeq']==1
            await quiet(ws)
            retry,_=await http(200)
            assert retry['runId']==run
            await http(409,b=dict(body,view='summary'))
            route=path+'/runs/'+run
            _,head=await http(200,route,headers(True),None,None,'GET')
            await http(304,route,dict(headers(True),**{'If-None-Match':head['ETag']}),None,None,'GET')
            ws2=await socket(True,consumer=second)
            await send(ws2,1,SUBSCRIBE,dict(runId=run))
            assert (await receive(ws2))[4]['runId']==run
            assert (await receive(ws2))[4]['eventSeq']==1
            assert await api.advance_fixture(run,info['access'])=='DecisionWait'
            for sock in (ws,ws2):
                assert (await receive(sock))[4]['status']=='DecisionWait'
            await send(ws,2,ACK,dict(runId=run,eventSeq=1))
            assert (await receive(ws))[1]==2
            await ws.close()
            await ws2.close()
            api.decisions.add(run)
            d=api.job(run)[0]
            hq.approved[run]=d
            hq.off=True
            assert await api.advance_fixture(run,info['access'])=='HQHold' and not adapters['muse'].runs
            ws=await socket(True)
            await send(ws,3,SUBSCRIBE,dict(runId=run))
            snap=(await receive(ws))[4]
            assert snap['acked']==1 and snap['eventSeq']==4
            assert [(await receive(ws))[4]['eventSeq'] for _ in range(3)]==[2,3,4]
            hq.off=False
            assert await api.advance_fixture(run,info['access'])=='Succeeded'
            await quiet(ws)
            await send(ws,4,ACK,dict(runId=run,eventSeq=4))
            assert (await receive(ws))[1]==4
            assert [(await receive(ws))[4]['status'] for _ in range(3)]==['Authorizing','Running','ProviderAccepted']
            await send(ws,5,ACK,dict(runId=run,eventSeq=7))
            await receive(ws)
            final=await receive(ws)
            assert final[:3]==(6,3,1) and final[4]['status']=='Succeeded'
            await quiet(ws)
            await ws.close()
            assert len(adapters['muse'].runs)==1
            ws2=await socket(True,consumer=second)
            await send(ws2,11,SUBSCRIBE,dict(runId=run))
            assert (await receive(ws2))[4]['acked']==0
            assert (await receive(ws2))[4]['eventSeq']==1
            await ws2.close()
            print('PASS independent authenticated consumer did not inherit ACK')

            print('PASS Portus v4 WSS binary x2, upgrade inert, shared POST key, ETag 304, replay 2..4, window=3, quiet intervals, terminal push 8',run)
            for cmd,view,expected in [('grok-status','health','Failed'),('muse-status','summary','Unknown')]:
                replay_key=uid()
                job,_=await http(202,'/desk-1/'+cmd,headers(cmd=cmd),dict(body,view=view),replay_key)
                replay=await socket(False,cmd)
                await send(replay,17,COMMAND,dict(key=replay_key,body=dict(body,view=view)))
                assert (await receive(replay))[4]['runId']==job['runId']
                await replay.close()
                other=job['runId']
                api.decisions.add(other)
                hq.approved[other]=api.job(other)[0]
                assert await api.advance_fixture(other,info['access'])==expected
                assert await api.advance_fixture(other,info['access'])==expected
                result,_=await http(200,'/desk-1/'+cmd+'/runs/'+other,headers(True,cmd),None,None,'GET')
                assert result['status']==expected
            assert api.reconcile_fixture(other)=='Succeeded'
            assert len(adapters['muse'].runs)==2
            print('PASS POST to WSS replay and unknown reconciliation without resending')
            print('PASS independent synthetic Grok failure, Muse unknown, 3 per-run HQ consumptions',len(hq.used))
            assert len(hq.used)==3
            for op,arg in [(65009,{}),(SUBSCRIBE,{'runId':uid()}),(ACK,{'runId':run,'eventSeq':99})]:
                ws=await socket(True)
                await send(ws,1,op,arg)
                await closed(ws)
            ws=await socket(True)
            await ws.send_bytes(b'X'*4097)
            await closed(ws)
            ws=await socket(True)
            invalid=bytearray(codec.encode(1,1,True,dict(runId=run),SUBSCRIBE))
            invalid[1]=0x4f
            await ws.send_bytes(invalid)
            await closed(ws)
            ws=await socket(True)
            await ws.send_bytes(codec.encode(1,1,True,dict(runId=run),SUBSCRIBE)[:-1]+b'xx')
            await closed(ws)
            ws=await socket(True)
            active=next(ch for ch in api.channels if not ch.ws.closed)
            api.revoked.add(active.claims['jti'])
            await closed(ws)
            print('PASS invalid kind/CRC rejected, live simulated Cr revocation')
            ws=await socket(True)
            target['verified']=False
            await closed(ws)
            print('PASS unknown operation, foreign run, unsolicited ACK, oversize, live ACL withdrawal')
            audit=[json.loads(row[0]) for row in parent.conn.execute('select event from action_audit')]
            assert any(row.get('ray')==ray and row.get('sessionId') and row.get('eventSeq')==8 for row in audit)
            assert all(not x.get('target') or x['target']=='desk-1' for x in audit)
            log=json.dumps(audit,indent=2)
            assert all(x not in log for x in ('forbidden-text','Authorization',key,'eyJ','health','summary',info['access']))
            (out/'audit.json').write_text(log)
            print('PASS scoped synthetic audit entries',len(audit),'no body, key or bearer; Cloudflare delivery untested')
    finally:
        await runner.cleanup()
        await hr.cleanup()
        parent.conn.close()


if __name__=='__main__':
    out=Path(sys.argv[1])
    out.mkdir()
    with tempfile.TemporaryDirectory() as tmp:
        asyncio.run(main(Path(tmp),out))
