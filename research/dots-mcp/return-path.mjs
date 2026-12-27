// In-memory MCP SDK and app clients. No product tools, credentials, real files or external sessions.
import {Client} from '@modelcontextprotocol/sdk/client/index.js';
import {Server} from '@modelcontextprotocol/sdk/server/index.js';
import {InMemoryTransport} from '@modelcontextprotocol/sdk/inMemory.js';
import {CallToolRequestSchema} from '@modelcontextprotocol/sdk/types.js';
import {DatabaseSync} from 'node:sqlite';
import {mkdtempSync,rmSync,readFileSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {MessageChannel} from 'node:worker_threads';
import {once} from 'node:events';
import {setImmediate as later} from 'node:timers/promises';
import assert from 'node:assert/strict';

const keys=['personal','foundation','game'];
// Only exact fixture bytes here. General typed input validation is in workflow_probe.cpp.
const files=keys.map(k=>readFileSync(new URL('./examples/'+k+'.json',import.meta.url),'utf8').trim());
const names=files.map(f=>JSON.parse(f).workflow);
const dir=mkdtempSync(join(tmpdir(),'cc-return-'));
const open=()=>new DatabaseSync(join(dir,'synthetic.sqlite'));
let db=open();
db.exec(`PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL;
 CREATE TABLE runs(chain TEXT PRIMARY KEY, run TEXT UNIQUE, owner TEXT, file TEXT, generation INTEGER, state TEXT, proof TEXT);
 CREATE TABLE inbox(chain TEXT PRIMARY KEY, seq INTEGER, result TEXT, resumed INTEGER);`);
const row=chain=>db.prepare('SELECT * FROM runs WHERE chain=?').get(chain);
const getInbox=chain=>db.prepare('SELECT * FROM inbox WHERE chain=?').get(chain);
const now=()=>performance.now();
const identity=a=>JSON.stringify([a.service,a.tenant,a.project,a.principal,a.location,a.session,a.model]);
const check=x=>{if(!x)throw Error('denied');};
const owner=(a,r)=>check(a.active && a.approved && r && r.owner===identity(a) && files[a.grant]===r.file);
const access=(a,r)=>{owner(a,r);check(r.generation===a.generation);};
function envelope(r,after=0) {
  const {chain,run,state}=r, seq=state==='pending'?1:2;
  const unit={unit:'1',name:'workflow',key:run,seq,status:seq===1?'accepted':state};
  if(state==='failed')unit.error={kind:'fixture',retryable:false};
  if(seq===2&&state!=='succeeded')unit.effect='none';
  return {chain,call:'1',seq,chainState:state,trace:seq>after?[unit]:[],
    ...(state==='succeeded'?{data:{reference:r.proof}}:{})};
}
function read(a,chain,after=0) {
  const r=row(chain);access(a,r);return envelope(r,after);
}
// Current generation comes only from the fixture's authentication service.
function reconnect(a,chain){
  const r=row(chain);owner(a,r);check(a.generation>r.generation);
  db.prepare('UPDATE runs SET generation=? WHERE chain=?').run(a.generation,chain);
  return read(a,chain,getInbox(chain)?.seq??0);
}
function app(a,op,args) {
  check(a.active && a.approved && args && files[a.grant]===args.file);
  if(op==='validate'){
    check(Object.keys(args).length===1);
    return {workflow:names[a.grant],rev:1};
  }
  check(op==='start' && args.confirm===true && Object.keys(args).length===3 &&
    typeof args.chain==='string' && /^[a-z][a-z0-9-]{0,47}$/.test(args.chain));
  // Exact immutable bytes, so start revalidates the entire request. Root call fixed to 1.
  const {chain,file}=args;
  const old=row(chain);
  if(old){access(a,old);check(old.file===file);return envelope(old);}
  db.prepare("INSERT INTO runs VALUES(?,?,?,?,?,'pending',NULL)").run(chain,'run-'+chain,identity(a),file,a.generation);
  return read(a,chain);
}
async function client(a){
  const server=new Server({name:'lab',version:'1'},{capabilities:{tools:{}}});
  const client=new Client({name:'synthetic',version:'1'});
  server.setRequestHandler(CallToolRequestSchema,({params})=>{
    try{return {content:[{type:'text',text:JSON.stringify(app(a,params.name,params.arguments))}]};}
    catch{return {isError:true,content:[{type:'text',text:'denied'}]};}
  });
  const [s,c]=InMemoryTransport.createLinkedPair();
  await server.connect(s);await client.connect(c);
  return {async call(name,args){
    const r=await client.callTool({name,arguments:args});
    check(!r.isError);return JSON.parse(r.content[0].text);
  },async close(){await client.close();await server.close();}};
}
// Private synthetic worker. No tool may call this.
function finish(chain,status,steps=[]){
  const r=row(chain); check(r.state==='pending' && ['succeeded','failed','cancelled','timed_out'].includes(status));
  if(status==='succeeded'&&r.file===files[2])check(steps.join(',')==='mock-admitted,observed,proof-ref,mock-evaluated');
  const proof=status==='succeeded'?'proof-'+r.run:null;
  assert.equal(db.prepare("UPDATE runs SET state=?,proof=? WHERE chain=? AND state='pending'").run(status,proof,chain).changes,1);
}
const {port1,port2}=new MessageChannel();
async function receive(a,chain,t={}){
  const after=getInbox(chain)?.seq??0;
  const env=read(a,chain,after);
  if(!env.trace.length || env.chainState==='pending')return false;
  check(env.seq===2 && env.chain===chain && env.trace[0].key===row(chain).run);
  db.prepare('INSERT OR IGNORE INTO inbox VALUES(?,?,?,0)').run(chain,env.seq,JSON.stringify(env));
  t.verified=now();
  return true;
}
async function resume(a,chain,t={}){
  await later(); // mock LLM resumption receipt only
  access(a,row(chain));
  const ok=db.prepare('UPDATE inbox SET resumed=1 WHERE chain=? AND resumed=0').run(chain).changes===1;
  t.resumed=now();return ok;
}
async function send(a,chain,t){
  access(a,row(chain));
  const got=once(port2,'message');
  t.sent=now();port1.postMessage({chain,seq:2});
  const [hint]=await got;t.received=now();
  assert.deepEqual(hint,{chain,seq:2});
  assert(await receive(a,hint.chain,t));
  assert(await resume(a,hint.chain,t));
}
const stats={};
const actor=(location,grant)=>({service:'fixture',tenant:'tenant',project:'project',principal:'person-'+grant,
  location,session:'session-'+location,model:'fixture-model',grant,active:true,approved:true,generation:1});
const request=(grant,chain)=>({file:files[grant],chain,confirm:true});
const steps=['mock-admitted','observed','proof-ref','mock-evaluated'];
async function faults(){
  const a=actor('cloud',2),api=await client(a),q=request(2,'recover');
  try{
    for(const args of [{...q,confirm:false},{...q,session:'other'},{...q,file:files[0]},{...q,file:'game-testing'}])
      await assert.rejects(api.call('start',args));
    a.approved=false; await assert.rejects(api.call('start',q));a.approved=true;
    assert(!row(q.chain));
    const pending=await api.call('start',q); assert.equal(pending.chainState,'pending');
    assert.throws(()=>app({...a,grant:1},'start',request(1,q.chain)));
    assert.throws(()=>finish(q.chain,'succeeded',steps.slice(0,3)));
    finish(q.chain,'succeeded',steps);
    assert.throws(()=>finish(q.chain,'failed'));
    db.close(); db=open();
    for(const k of ['principal','model','session','location','project','tenant','service'])
      assert.throws(()=>read({...a,[k]:'other'},q.chain));
    const b={...a,generation:2};
    assert.equal(reconnect(b,q.chain).seq,2);
    assert.throws(()=>read(a,q.chain));assert.throws(()=>reconnect(a,q.chain));
    assert(await receive(b,q.chain));
    b.active=false;await assert.rejects(resume(b,q.chain));
    db.close();db=open();b.active=true;
    assert(await resume(b,q.chain));assert(!await resume(b,q.chain));assert(!await receive(b,q.chain));
    assert.equal(read(b,q.chain,2).trace.length,0);
    assert.equal(app(b,'start',q).chainState,'succeeded');
    console.log('PASS lost response, idempotency conflict, proof gate, recovery, ACL, generation fencing, stale/revoked, single mock resume');
  }finally{await api.close();}
}
async function measure(location,grant){
  const a=actor(location,grant),api=await client(a);
  const out=stats[location]??=[];
  try{
    assert.deepEqual(await api.call('validate',{file:files[grant]}),{workflow:names[grant],rev:1});
    for(let i=0;i<20;i++){
      const chain=location+'-'+grant+'-'+i, args=request(grant,chain);
      assert(!row(chain));
      const t={issue:now()};
      const pending=i%2?app(a,'start',args):await api.call('start',args);
      t.pending=now();
      assert.equal(pending.chainState,'pending');assert.equal(pending.trace[0].key,'run-'+chain);
      assert.deepEqual(i%2?await api.call('start',args):app(a,'start',args),pending);
      const status=['succeeded','failed','cancelled','timed_out'][i%4];
      finish(chain,status,steps);t.saved=now();
      await send(a,chain,t);
      assert.equal(JSON.parse(getInbox(chain).result).chainState,status);
      assert(!await receive(a,chain));
      out.push({location,grant,chain,first:i%2?'app':'mcp',status,
        issue_pending:t.pending-t.issue,save_send:t.sent-t.saved,send_receive:t.received-t.sent,
        receive_verified:t.verified-t.received,verified_resume:t.resumed-t.verified,save_resume:t.resumed-t.saved});
    }
    console.log('PASS',location,names[grant],'MCP/app same run, 4 terminal states, no duplicate receipt');
  }finally{await api.close();}
}
try{
  await faults();
  for(const location of ['cloud','local'])for(const grant of [0,1,2])await measure(location,grant);
  assert.equal(db.prepare('SELECT count(*) n FROM runs').get().n,121);
  for(const [location,rows] of Object.entries(stats)){
    for(const first of ['mcp','app']){
      const group=rows.filter(r=>r.first===first);
      const stagesMs={};
      for(const k of Object.keys(group[0]).slice(5)){
        const values=group.map(r=>r[k]).sort((a,b)=>a-b);
        const pct=n=>+values[Math.ceil(n*values.length)-1].toFixed(3);
        stagesMs[k]={p50:pct(.5),p95:pct(.95)};
      }
      console.log(JSON.stringify({location,first,n:group.length,stagesMs}));
    }
    if(process.env.LAB_RAW==='1')for(const r of rows)console.log(JSON.stringify(r));
  }
}finally{port1.close();port2.close();db.close();rmSync(dir,{recursive:true,force:true});}
