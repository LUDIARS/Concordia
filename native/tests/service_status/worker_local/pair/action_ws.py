"""External API fixture. These three operation IDs are local test constants only."""
import asyncio
import ctypes
import json
import re
import struct
import cbor2
from aiohttp import web, WSMsgType
from lab import uid, verify

COMMAND,SUBSCRIBE,ACK=65001,65002,65003
PROTO='cc-action-lab.4'
FINAL={'Succeeded','Failed','Denied'}
WINDOW=3


class Codec:
    def __init__(self,lib):
        self.lib=ctypes.CDLL(str(lib))
    def encode(self,k,i,last,data,op=None):
        body=cbor2.dumps(data,canonical=True)
        if op is not None:
            body=struct.pack('>HHHH',op,1,0,0)+body
        out=ctypes.create_string_buffer(4096)
        n=self.lib.frame(k,i,int(last),body,len(body),out)
        if n<=0:
            raise ValueError()
        return out.raw[:n]
    def decode(self,b):
        out=ctypes.create_string_buffer(4100)
        n=self.lib.parse(b,len(b),out)
        if n<=4:
            raise ValueError()
        k,i,last=struct.unpack('>BHB',out.raw[:4])
        body=out.raw[4:n]
        op=None
        if k==1:
            op,v,a,s=struct.unpack('>HHHH',body[:8])
            if (v,a,s,last)!=(1,0,0,1):
                raise ValueError()
            body=body[8:]
        value=cbor2.loads(body)
        if type(value)!=dict or cbor2.dumps(value,canonical=True)!=body:
            raise ValueError()
        return k,i,last,op,value


class Channel:
    def __init__(self,api,r,trace,claims):
        self.api,self.r,self.trace,self.claims=api,r,trace,claims
        self.ws=web.WebSocketResponse(protocols=(PROTO,),max_msg_size=4096,compress=False,heartbeat=10)
        self.trace['sessionId']=uid()
        self.consumer=claims['consumer']
        self.event=asyncio.Event()
        self.run=self.wire=None
        self.seen=set()
        self.sent=self.acked=0
        self.final=False

    def check(self):
        c=verify(self.api.parent.pub,self.r.headers['Authorization'][7:],'cc-action')
        if c!=self.claims or c['jti'] in self.api.revoked or not self.api.eligible(c['target'],c['route'],c['sub']):
            raise ValueError()
        if self.run:
            d,_,_=self.api.job(self.run)
            if d['generation']!=self.api.targets[c['target']]['generation']:
                raise ValueError()

    async def send(self,kind,i,last,obj):
        self.check()
        await asyncio.wait_for(self.ws.send_bytes(self.api.codec.encode(kind,i,last,obj)),2)
        self.api.audit(dict(self.trace,direction='out',wireId=i,eventSeq=obj.get('eventSeq'),kind=kind))

    async def receive(self,msg):
        self.check()
        if msg.type!=WSMsgType.BINARY:
            raise ValueError()
        k,i,last,op,obj=self.api.codec.decode(msg.data)
        if k!=1 or i in self.seen or len(self.seen)>=128:
            raise ValueError()
        self.seen.add(i)
        if op==ACK:
            if (not self.run or set(obj)!={'runId','eventSeq'} or obj['runId']!=self.run or
                    type(obj['eventSeq'])!=int or not self.acked<=obj['eventSeq']<=self.sent):
                raise ValueError()
            self.acked=obj['eventSeq']
            self.api.db.execute('INSERT INTO action_ack VALUES(?,?,?) ON CONFLICT(run,consumer) DO UPDATE SET seq=max(seq,excluded.seq)',(self.run,self.consumer,self.acked))
            self.api.audit(dict(self.trace,direction='in',requestId=uid(),wireId=i,eventSeq=self.acked,kind='ack'))
            await self.send(2,i,True,dict(runId=self.run,eventSeq=self.acked))
            return
        if self.run or op not in (COMMAND,SUBSCRIBE):
            raise ValueError()
        self.trace['requestId']=uid()
        if op==COMMAND:
            if self.claims['scope']!='action.submit' or set(obj)!={'key','body'} or type(obj['key'])!=str:
                raise ValueError()
            code,res=self.api.submit(self.trace,self.claims,obj['key'],obj['body'])
        else:
            if self.claims['scope']!='action.read' or set(obj)!={'runId'} or not isinstance(obj['runId'],str):
                raise ValueError()
            code,res=self.api.read(self.claims,obj['runId'])
        if code not in (200,202):
            raise ValueError()
        self.run,self.wire=res['runId'],i
        self.trace.update(runId=self.run,jobId=res['jobId'])
        self.api.audit(dict(self.trace,direction='in',wireId=i,kind='command' if op==COMMAND else 'subscribe'))
        self.acked=self.sent=(self.api.db.execute('SELECT seq FROM action_ack WHERE run=? AND consumer=?',(self.run,self.consumer)).fetchone() or (0,))[0]
        latest=self.api.latest(self.run)
        self.final=res['status'] in FINAL and latest==self.acked
        await self.send(2,i,self.final,dict(res,snapshot=True,eventSeq=latest,acked=self.acked,
                                          requestId=self.trace['requestId'],sessionId=self.trace['sessionId']))

    async def flush(self):
        if not self.run or self.final:
            return
        changes=self.api.db.execute('SELECT seq,phase FROM action_events WHERE run=? AND seq>? ORDER BY seq LIMIT ?',
                                    (self.run,self.sent,WINDOW-(self.sent-self.acked))).fetchall()
        for seq,phase in changes:
            if seq!=self.sent+1:
                raise ValueError()
            self.final=phase in FINAL
            await self.send(6,self.wire,self.final,dict(runId=self.run,status=phase,eventSeq=seq,requestId=self.trace['requestId']))
            self.sent=seq
            if self.final:
                break

    async def serve(self):
        await self.ws.prepare(self.r)
        self.api.channels.add(self)
        self.api.audit(dict(self.trace,http=101))
        reader=asyncio.create_task(self.ws.receive())
        try:
            while not self.ws.closed:
                self.check()
                self.event.clear()
                await self.flush()
                pulse=asyncio.create_task(self.event.wait())
                try:
                    await asyncio.wait([reader,pulse],timeout=.5,return_when=asyncio.FIRST_COMPLETED)
                finally:
                    pulse.cancel()
                if reader.done():
                    msg=reader.result()
                    if msg.type in (WSMsgType.CLOSE,WSMsgType.CLOSED,WSMsgType.ERROR):
                        break
                    await self.receive(msg)
                    reader=asyncio.create_task(self.ws.receive())
        except (ValueError,TypeError,KeyError,struct.error,cbor2.CBORDecodeError,web.HTTPException,ConnectionError,TimeoutError):
            self.api.audit(dict(self.trace,requestId=uid(),authorized=False,kind='rejected'))
            await self.ws.close(code=1008)
        finally:
            reader.cancel()
            self.api.channels.discard(self)
        return self.ws
