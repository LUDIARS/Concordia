"""Isolated parent boundary. One event loop, one SQLite connection."""
from lab import db, verify, require, post, now, pin, web, json, hashlib

class Parent:
    def __init__(self,path,hq,pub,tls):
        self.conn=db(path,'''CREATE TABLE IF NOT EXISTS nodes(id PRIMARY KEY, info, seen, revoked DEFAULT 0);
            CREATE TABLE IF NOT EXISTS queue(seq INTEGER PRIMARY KEY AUTOINCREMENT,run UNIQUE,node,body,acked DEFAULT 0,work DEFAULT "");''')
        self.hq,self.pub,self.tls=hq,pub,tls
        self.live={}
        self.links={}
        self.app=web.Application(client_max_size=4096)
        self.app.router.add_post('/pair',self.exchange)
        self.app.router.add_get('/link',self.link)
        self.app.router.add_get('/poll',self.poll)
        self.app.router.add_post('/ack',self.short_ack)
        self.rate_limit=False

    async def short_ack(self,r):
        n=self.auth(r)
        require(n not in self.live)
        d=await r.json()
        require(type(d) is dict and set(d)=={'ack'} and type(d['ack']) is str)
        self.ack(n,d['ack'])
        return web.json_response({'accepted':True})

    async def exchange(self,r):
        d=await r.json()
        require(type(d) is dict and set(d)=={'id','token'} and all(type(v) is str for v in d.values()))
        res=await post(self.hq+'/exchange',self.tls,d)
        n=res['node']
        self.conn.execute('insert into nodes(id,info,seen) values(?,?,0)',(n['node'],json.dumps(n)))
        return web.json_response(res,headers={'Cache-Control':'no-store'})

    def auth(self,r):
        require(len(r.headers.getall('Authorization',[]))==1 and r.headers['Authorization'].startswith('Bearer '))
        c=verify(self.pub,r.headers.get('Authorization','').removeprefix('Bearer '),'worker')
        n=c['node']
        require(c.get('sub')==c.get('owner') and c.get('org')=='demo')
        row=self.conn.execute('select info from nodes where id=? and revoked=0',(n,)).fetchone()
        require(row and c['scope']=='connect' and all(c[k]==v for k,v in json.loads(row[0]).items()))
        self.conn.execute('update nodes set seen=? where id=?',(now(),n))
        return n

    def queue(self,n):
        return [dict(json.loads(row[1]),seq=row[0]) for row in self.conn.execute('select seq,body from queue where node=? and acked=0 order by seq limit 8',(n,))]

    def ack(self,n,run):
        require(self.conn.execute('update queue set acked=1 where node=? and run=?',(n,run)).rowcount==1)

    async def link(self,r):
        n=self.auth(r)
        require(n not in self.live)
        ws=web.WebSocketResponse(compress=False,receive_timeout=12,max_msg_size=4096)
        self.live[n]=ws
        self.links[n]=r
        try:
            await ws.prepare(r)
            await ws.send_json(self.queue(n))
            async for msg in ws:
                self.auth(r)
                d=msg.json()
                require(type(d) is dict)
                if set(d)=={'status','runId'} and d.get('status') in ('hold','verified','pending'):
                    require(self.conn.execute('select 1 from queue where run=? and node=?',(d['runId'],n)).fetchone())
                    self.conn.execute('update queue set work=? where node=? and run=?',(d['status'],n,d['runId']))
                elif set(d)=={'ack'} and type(d['ack']) is str:
                    self.ack(n,d['ack'])
                else:
                    require(set(d)=={'heartbeat'} and d['heartbeat'] is True)
                await ws.send_json(self.queue(n))
        finally:
            self.live.pop(n,None)
            self.links.pop(n,None)
        return ws

    async def poll(self,r):
        n=self.auth(r)
        require(n not in self.live)
        if self.rate_limit:
            return web.Response(status=429,headers={'Retry-After':'1'})
        require(list(r.query)==['cursor'] and r.query['cursor'].isascii()
                and r.query['cursor'].isdigit() and len(r.query['cursor'])<=19)
        items=self.queue(n)
        tag='"'+hashlib.sha256(json.dumps([n,items]).encode()).hexdigest()+'"'
        # Never skip unacknowledged holes, even if below advisory cursor.
        if r.headers.get('If-None-Match')==tag and not items:
            return web.Response(status=304,headers={'ETag':tag})
        return web.json_response(items,headers={'ETag':tag,'Cache-Control':'no-store'})

    def listing(self):
        return [dict(json.loads(raw),seen=seen,state='revoked' if revoked else
                     'online' if n in self.live and now()-seen<=12 else 'offline',
                     work=(self.conn.execute('select work from queue where node=? order by seq desc limit 1',(n,)).fetchone() or ('',))[0],
                     pending=self.conn.execute('select count(*) from queue where node=? and acked=0',(n,)).fetchone()[0]) for n,raw,seen,revoked in self.conn.execute('select * from nodes')]

    async def dispatch(self,n,run):
        target=next((i for i in self.listing() if i['node']==n and i['state']!='revoked'),None)
        require(target and target['org']=='demo' and target['cap']=='observe')
        d=dict(pin(target),runId=run,idem=run)
        if not self.conn.execute('insert or ignore into queue(run,node,body) values(?,?,?)',(run,n,json.dumps(d))).rowcount:
            require(json.loads(self.conn.execute('select body from queue where run=?',(run,)).fetchone()[0])==d)
        elif self.live.get(n):
            try:
                verify(self.pub,self.links[n].headers['Authorization'][7:],'worker')
                await self.live[n].send_json(self.queue(n))
            except (web.HTTPForbidden,ConnectionError):
                await self.live[n].close()
        return d
