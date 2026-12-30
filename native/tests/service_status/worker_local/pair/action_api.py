"""Isolated, mTLS-only parent ingress. No module-level registrations."""
import hashlib
import json
import re
import sqlite3
from datetime import datetime, timezone

from aiohttp import web
from lab import uid, verify, post
from action_ws import Channel, PROTO

HEX = r'[a-f0-9]{32}'
PATH = re.compile(r'/([a-z0-9][a-z0-9-]{0,63})/([a-z0-9-]{1,32})(?:/runs/('+HEX+'))?')
ACTIONS = {'muse-status':'muse','grok-status':'grok'}


def unique(items):
    if len(items) != len(dict(items)):
        raise ValueError()
    return dict(items)


def one(r,key):
    values=r.headers.getall(key,[])
    return values[0] if len(values)==1 else ''


def digest(obj):
    return hashlib.sha256(json.dumps(obj,sort_keys=True).encode()).hexdigest()


class ActionAPI:
    def __init__(self,parent,targets,hq_url,tls,edge_sha,adapters,codec):
        self.codec,self.channels=codec,set()
        self.parent=parent
        self.targets=targets
        self.decisions=set()
        self.revoked=set()
        self.adapters=adapters
        self.hq_url,self.tls,self.edge_sha=hq_url,tls,edge_sha
        self.db=parent.conn
        self.db.executescript('''
        CREATE TABLE IF NOT EXISTS action_jobs(
          run TEXT PRIMARY KEY, job TEXT UNIQUE, actor TEXT, idem TEXT, payload TEXT,
          phase TEXT, trace TEXT, UNIQUE(actor,idem));
        CREATE TABLE IF NOT EXISTS action_events(run TEXT,seq INTEGER,phase TEXT,PRIMARY KEY(run,seq));
        CREATE TABLE IF NOT EXISTS action_ack(run TEXT,consumer TEXT,seq INTEGER,PRIMARY KEY(run,consumer));
        CREATE TABLE IF NOT EXISTS action_audit(event TEXT);
        ''')
        self.app=web.Application(client_max_size=256)
        self.app.router.add_route('*','/{tail:.*}',self.handle)

    def latest(self,run):
        return self.db.execute('SELECT coalesce(max(seq),0) FROM action_events WHERE run=?',(run,)).fetchone()[0]

    def change(self,run,phase):
        seq=self.latest(run)+1
        self.db.execute('INSERT INTO action_events VALUES(?,?,?)',(run,seq,phase))
        for channel in self.channels:
            if channel.run==run:
                channel.event.set()
        return seq

    def audit(self,event):
        data=dict(event,time=datetime.now(timezone.utc).isoformat())
        self.db.execute('INSERT INTO action_audit VALUES(?)',(json.dumps(data),))

    def eligible(self,target,command,sub):
        t=self.targets.get(target)
        if not t or not t['verified'] or t['org']!='demo' or sub!=t['subject'] or command not in t['actions']:
            return None
        return next((n for n in self.parent.listing() if n['node']==t['node'] and
                     n['state']!='revoked' and n['org']==t['org'] and n['owner']==sub),None)

    async def handle(self,r):
        e=dict(requestId=uid(),authorized=False,method=r.method if r.method in ('GET','POST') else 'other')
        code=500
        try:
            code,data=await self.route(r,e)
            if code==101:
                return await data.serve()
        except web.HTTPException as err:
            code,data=err.status,{}
        except (ValueError,TypeError,RecursionError):
            code,data=400,{}
        except sqlite3.Error:
            code,data=503,{}
        headers={'Cache-Control':'no-store','X-Request-ID':e['requestId']}
        if r.method=='GET' and code in (200,304):
            headers['ETag']='"'+e['runId']+'-'+str(self.latest(e['runId']))+'"'
        if code==202:
            headers['Location']=r.path+'/runs/'+data['runId']
        self.audit(dict(e,http=code))
        return web.json_response(dict(data,requestId=e['requestId']),status=code,headers=headers)

    async def route(self,r,e):
        ssl=r.transport.get_extra_info('ssl_object')
        peer=ssl and ssl.getpeercert(binary_form=True)
        if not peer or hashlib.sha256(peer).hexdigest()!=self.edge_sha:
            return 403,{}
        ray=one(r,'Cf-Ray')
        if re.fullmatch(r'[0-9A-Fa-f]{16,32}-[A-Z]{3}',ray):
            e['ray']=ray
        if one(r,'Host')!='cc.ai-run-do.com' or 'X-HTTP-Method-Override' in r.headers:
            return 403,{}
        m=PATH.fullmatch(r.raw_path)
        if not m:
            return 404,{}
        target,cmd,run=m.groups()
        if target in self.targets:
            e['target']=target
        if cmd in ACTIONS:
            e['action']=cmd
        upgrade=r.method=='GET' and not run and one(r,'Upgrade').lower()=='websocket'
        if not upgrade and r.method!=('GET' if run else 'POST'):
            return 405,{}
        bearer=one(r,'Authorization')
        if not bearer.startswith('Bearer ') or len(bearer)>2048:
            return 401,{}
        try:
            c=verify(self.parent.pub,bearer[7:],'cc-action')
        except web.HTTPForbidden:
            return 401,{}
        sub=c.get('sub')
        if (not isinstance(c.get('jti'),str) or c['jti'] in self.revoked or c.get('org')!='demo' or c.get('target')!=target or c.get('route')!=cmd
                or c.get('scope') not in (('action.read','action.submit') if upgrade else (('action.read' if run else 'action.submit'),))
                or not isinstance(sub,str) or cmd not in ACTIONS):
            return 403,{}
        node=self.eligible(target,cmd,sub)
        if not node:
            return 403,{}
        if upgrade:
            if not isinstance(c.get('consumer'),str) or not re.fullmatch(HEX,c['consumer']):
                return 403,{}
            if one(r,'Sec-WebSocket-Protocol')!=PROTO or r.headers.get('Origin') is not None:
                return 403,{}
            e['authorized']=True
            return 101,Channel(self,r,e,c)
        e['authorized']=True
        if run:
            if r.can_read_body:
                return 400,{}
            code,res=self.read(c,run)
            if code==200:
                e.update(jobId=res['jobId'],runId=run,phase=res['status'])
                tag='"'+run+'-'+str(self.latest(run))+'"'
                if one(r,'If-None-Match')==tag:
                    return 304,{}
            return code,res
        if one(r,'Content-Type')!='application/json' or 'Content-Encoding' in r.headers:
            return 415,{}
        key=one(r,'Idempotency-Key')
        if not re.fullmatch(HEX,key):
            return 400,{}
        raw=await r.read()
        if len(raw)>256:
            return 413,{}
        obj=json.loads(raw.decode('utf8'),object_pairs_hook=unique)
        return self.submit(e,c,key,obj)

    def read(self,c,run):
        actor=digest([c['org'],c['sub']])
        target,cmd=c['target'],c['route']
        node=self.eligible(target,cmd,c['sub'])
        if not node or not re.fullmatch(HEX,run):
            return 403,{}
        row=self.db.execute('SELECT job,payload,phase FROM action_jobs WHERE run=? AND actor=?',(run,actor)).fetchone()
        if not row:
            return 404,{}
        job,raw,phase=row
        p=json.loads(raw)
        if (p['target'],p['action'],p['node'],p['generation'])!=(target,cmd,node['node'],self.targets[target]['generation']):
            return 404,{}
        return 200,dict(jobId=job,runId=run,status=phase,provider=p['provider'],revision=1,eventSeq=self.latest(run))

    def submit(self,e,c,key,obj):
        target,cmd,sub=c['target'],c['route'],c['sub']
        actor=digest([c['org'],sub])
        node=self.eligible(target,cmd,sub)
        if not node or not re.fullmatch(HEX,key):
            return 403,{}
        if (type(obj)!=dict or set(obj)!={'revision','view'} or type(obj['revision'])!=int
                or obj['revision']!=1 or obj['view'] not in ('health','summary')):
            return 422,{}
        p=dict(org='demo',owner=sub,node=node['node'],target=target,action=cmd,
               generation=self.targets[target]['generation'],workflow='fixture/'+cmd,
               provider=ACTIONS[cmd],revision=1,hash=digest([cmd,1,obj]),view=obj['view'],
               audience='fixture-service',scope='status.read',ref='fixture-reader')
        idem=digest(key)
        with self.db:
            self.db.execute('BEGIN IMMEDIATE')
            row=self.db.execute('SELECT run,job,payload,phase FROM action_jobs WHERE actor=? AND idem=?',(actor,idem)).fetchone()
            if row:
                run,job,old,phase=row
                if json.loads(old)!=p:
                    return 409,{}
                code=200
            else:
                run,job,phase,code=uid(),uid(),'Pending',202
                self.change(run,phase)
                trace=dict(e,jobId=job,runId=run)
                self.db.execute('INSERT INTO action_jobs VALUES(?,?,?,?,?,?,?)',
                                (run,job,actor,idem,json.dumps(p),phase,json.dumps(trace)))
        e.update(jobId=job,runId=run,phase=phase)
        return code,dict(jobId=job,runId=run,status=phase,provider=p['provider'],revision=1)

    def job(self,run):
        raw,state,trace=self.db.execute('SELECT payload,phase,trace FROM action_jobs WHERE run=?',(run,)).fetchone()
        return dict(json.loads(raw),runId=run),state,json.loads(trace)

    def reconcile_fixture(self,run):
        # A separate provider observation, never a resend.
        d,state,trace=self.job(run)
        adapter=self.adapters[d['provider']]
        if state!='Unknown' or not self.eligible(d['target'],d['action'],d['owner']):
            return state
        if self.targets[d['target']]['generation']!=d['generation']:
            return state
        phase=adapter.observe(run)
        if phase not in ('Succeeded','Failed'):
            return state
        with self.db:
            self.db.execute('BEGIN IMMEDIATE')
            if self.db.execute("UPDATE action_jobs SET phase=? WHERE run=? AND phase='Unknown'",(phase,run)).rowcount:
                seq=self.change(run,phase)
                self.audit(dict(trace,phase=phase,provider=d['provider'],eventSeq=seq,recovered=True))
        return self.job(run)[1]

    async def advance_fixture(self,run,access):
        """Trusted harness only. No HTTP endpoint to approve or launch."""
        d,state,trace=self.job(run)
        if state not in ('Pending','HQHold','DecisionWait'):
            return state
        def current():
            t=self.eligible(d['target'],d['action'],d['owner'])
            return t and t['node']==d['node'] and self.targets[d['target']]['generation']==d['generation']
        def mark(phase):
            if phase==self.job(run)[1]:
                return phase
            with self.db:
                self.db.execute('BEGIN IMMEDIATE')
                self.db.execute('UPDATE action_jobs SET phase=? WHERE run=?',(phase,run))
                seq=self.change(run,phase)
                self.audit(dict(trace,phase=phase,provider=d['provider'],eventSeq=seq))
            return phase
        if not current():
            return mark('Denied')
        if run not in self.decisions:
            return mark('DecisionWait')
        mark('Authorizing')
        try:
            grant=await post(self.hq_url+'/grant',self.tls,dict(d,stepId='inspect'),access)
            if 'grant' not in grant:
                return mark('Unknown')
            if not current() or run not in self.decisions:
                return mark('Denied')
            await post(self.hq_url+'/consume',self.tls,grant,access)
            grant.clear()
        except (web.HTTPForbidden,OSError,TimeoutError):
            return mark('HQHold')
        if not current() or run not in self.decisions:
            return mark('Denied')
        adapter=self.adapters[d['provider']]
        mark('Running')
        try:
            accepted=adapter.accept(run,d['view'])
        except TimeoutError:
            return mark('Unknown')
        if not accepted:
            return mark('Failed')
        mark('ProviderAccepted')
        return mark('Succeeded' if adapter.result(run) else 'Failed')
