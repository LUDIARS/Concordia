"""Internal TLS test only. All endpoints and keys are created by the test harness."""
import asyncio, ctypes, hashlib, json, secrets, sqlite3, time, uuid
import jwt
from aiohttp import web, ClientSession, ClientTimeout
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

def uid():
    return uuid.uuid4().hex

def now():
    return int(time.time())

def require(test):
    if not test:
        raise web.HTTPForbidden()

def pin(node):
    return dict(org=node['org'],owner=node['owner'],node=node['node'],cap='observe',
                workflow='fixture/status',revision=1,hash=hashlib.sha256(b'fixture/status@1:observe').hexdigest(),
                ref='fixture-reader',scope='status.read')

def db(path,ddl):
    conn=sqlite3.connect(path,isolation_level=None)
    conn.executescript(ddl)
    return conn

async def endpoint(app,tls):
    runner=web.AppRunner(app,access_log=None)
    await runner.setup()
    site=web.TCPSite(runner,'127.0.0.1',0,ssl_context=tls)
    await site.start()
    return runner,'https://127.0.0.1:'+str(runner.addresses[0][1])

async def post(url,tls,obj,token=''):
    async with ClientSession(timeout=ClientTimeout(total=3)) as c:
        async with c.post(url,json=obj,ssl=tls,allow_redirects=False,
                          headers={'Authorization':'Bearer '+token}) as r:
            require(r.status==200)
            return await r.json()

class HQ:
    def __init__(self):
        self.key=Ed25519PrivateKey.generate()
        self.invites={}
        self.approved={}
        self.revoked=set()
        self.issued={}
        self.used=set()
        self.off=False
        self.shift=0
        self.audit=[]
        self.app=web.Application()
        self.app.router.add_post('/exchange',self.exchange)
        self.app.router.add_post('/grant',self.grant)
        self.app.router.add_post('/consume',self.consume)

    def sign(self,claims,aud,ttl):
        return jwt.encode(dict(claims,iss='fixture-cr',aud=aud,exp=now()+ttl,jti=uid()),self.key,algorithm='EdDSA')

    def invite(self,base,owner,env,ttl=45,org='demo'):
        reg=uid()
        ticket=self.sign(dict(reg=reg,org=org,sub=owner,scope='pair',env=env),'parent',ttl)
        self.invites[reg]=hashlib.sha256(ticket.encode()).digest()
        return base+'/pair#id='+reg+'&token='+ticket

    async def exchange(self,r):
        d=await r.json()
        c=verify(self.key.public_key(),d['token'],'parent')
        require(c['org']=='demo' and c['sub'] and c['scope']=='pair' and c['reg']==d['id']
                and self.invites.get(c['reg'])==hashlib.sha256(d['token'].encode()).digest())
        del self.invites[c['reg']]
        n=dict(node=uid(),org=c['org'],owner=c['sub'],env=c['env'],cap='observe')
        return web.json_response(dict(node=n,access=self.sign(dict(n,scope='connect',sub=n['owner']),'worker',180)))

    def check(self,r,d):
        if self.off:
            raise web.HTTPServiceUnavailable()
        c=verify(self.key.public_key(),r.headers['Authorization'].removeprefix('Bearer '),'worker')
        expected=self.approved.get(d.get('runId'))
        require(c['scope']=='connect' and c['node'] not in self.revoked and expected
                and expected=={k:v for k,v in d.items() if k!='stepId'}
                and all(d[k]==c[k] for k in ('node','owner','org'))
                and d['stepId'] in ('inspect','verify') and d['audience']=='fixture-service')
        return (d['runId'],d['stepId'])

    async def grant(self,r):
        d=await r.json()
        k=self.check(r,d)
        if k in self.used:
            return web.json_response({'state':'consumed'})
        if k not in self.issued or self.issued[k][0]<=now()+self.shift:
            self.audit.append(k)
            self.issued[k]=(now()+self.shift+15,uid())
        end,nonce=self.issued[k]
        return web.json_response({'grant':self.sign(dict(d,nonce=nonce),'fixture-service',min(15,end-now()-self.shift))})

    async def consume(self,r):
        c=verify(self.key.public_key(),(await r.json())['grant'],'fixture-service')
        d={k:v for k,v in c.items() if k not in ('iss','aud','jti','exp','nonce')}
        k=self.check(r,d)
        end,nonce=self.issued[k]
        require(end>now()+self.shift and nonce==c['nonce'] and k not in self.used)
        self.used.add(k)
        return web.json_response({'state':'verified'})

def verify(pub,token,aud):
    try:
        return jwt.decode(token,pub,algorithms=['EdDSA'],audience=aud,issuer='fixture-cr',
                          options={'require':['exp','jti','aud','iss']})
    except jwt.InvalidTokenError:
        raise web.HTTPForbidden() from None

class Child:
    def __init__(self,path,parent,hq,tls,lib):
        self.conn=db(path,'CREATE TABLE IF NOT EXISTS inbox(run PRIMARY KEY, body);')
        self.parent,self.hq,self.tls=parent,hq,tls
        self.guard=ctypes.CDLL(str(lib)).admit
        self.guard.argtypes=[ctypes.c_char_p,ctypes.c_char_p]
        self.ws=self.session=self.node=None
        self.access=''
        self.state='unpaired'
        self.conn.execute('create table if not exists starts(run primary key)')
        self.conn.execute('create table if not exists positions(seq integer primary key, run unique)')
        self.tag=''
        self.failures=0
        self.next_delay=0
        self.starts=[]

    async def pair(self,link):
        import re
        match=re.fullmatch(re.escape(self.parent)+r'/pair#id=([a-f0-9]{32})&token=([A-Za-z0-9._-]+)',link)
        require(match and not self.node)
        d=await post(self.parent+'/pair',self.tls,dict(id=match[1],token=match[2]))
        self.node,self.access=d['node'],d['access']
        self.state='paired'

    def receive(self,message):
        d=dict(message)
        seq=d.pop('seq',None)
        require(type(seq) is int and seq>0)
        require(self.guard(json.dumps(pin(self.node)).encode(),json.dumps(d).encode()))
        raw=json.dumps(d,sort_keys=True)
        self.conn.execute('insert or ignore into inbox values(?,?)',(d['runId'],raw))
        require(self.conn.execute('select body from inbox where run=?',(d['runId'],)).fetchone()[0]==raw)
        self.conn.execute('insert or ignore into positions values(?,?)',(seq,d['runId']))
        require(self.conn.execute('select run from positions where seq=?',(seq,)).fetchone()==(d['runId'],))
        self.state='pending'
        return d

    async def short(self):
        require(self.ws is None)
        cursor=self.conn.execute('select coalesce(max(seq),0) from positions').fetchone()[0]
        async with ClientSession(timeout=ClientTimeout(total=3)) as c:
            async with c.get(self.parent+'/poll?cursor='+str(cursor),ssl=self.tls,allow_redirects=False,
                  headers={'Authorization':'Bearer '+self.access,'If-None-Match':self.tag}) as r:
                if r.status in (429,503):
                    self.failures+=1
                    self.next_delay=delay(True,self.failures,int(r.headers.get('Retry-After','0')))
                    return r.status,0,[]
                require(r.status in (200,304))
                self.failures=0
                body=await r.read()
                self.tag=r.headers['ETag']
                items=json.loads(body) if body else []
                for item in items:
                    self.receive(item)
                self.next_delay=delay(bool(items))
                return r.status,len(body),items

    async def recover(self):
        # Called by the worker on a transport close, never on a denied upgrade.
        require(self.ws is not None and self.ws.closed)
        await self.close()
        return await self.short()

    async def report(self,d):
        await self.ws.send_json(dict(status=self.state,runId=d['runId']))
        return await self.ws.receive_json(timeout=2)


    async def connect(self):
        require(self.node and not self.session)
        self.session=ClientSession()
        try:
            self.ws=await self.session.ws_connect('wss'+self.parent[5:]+'/link',ssl=self.tls,
                    headers={'Authorization':'Bearer '+self.access},compress=0,heartbeat=4)
            self.state='online'
            return await self.ws.receive_json(timeout=2)
        except Exception:
            await self.close()
            raise

    async def close(self):
        if self.session:
            if self.ws:
                await self.ws.close()
            await self.session.close()
            self.session=self.ws=None
            self.state='offline'

    async def step(self,d,step):
        row=self.conn.execute('select body from inbox where run=?',(d['runId'],)).fetchone()
        require(row and json.loads(row[0])==d)
        try:
            ticket=await post(self.hq+'/grant',self.tls,dict(d,stepId=step,audience='fixture-service'),self.access)
            if 'grant' in ticket:
                await post(self.hq+'/consume',self.tls,ticket,self.access)
                ticket.clear()
                if step=='inspect' and self.conn.execute('insert or ignore into starts values(?)',(d['runId'],)).rowcount:
                    proc=await asyncio.create_subprocess_exec('/usr/bin/true',env={})
                    self.starts.append((proc.pid,await proc.wait()))
            self.state='verified' if 'state' not in ticket else 'reconcile'
        except (web.HTTPForbidden, OSError, asyncio.TimeoutError):
            self.state='hold'


def delay(active, failures=0, retry_after=0):
    base=min(60,(1 if active else 15)*2**min(failures,6))
    return max(retry_after,base*(.9+secrets.randbelow(201)/1000))
