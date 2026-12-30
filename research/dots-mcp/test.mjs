import {mkdtempSync,rmSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import assert from 'node:assert/strict';
import {fixture} from './bridge.mjs';
import {consumer} from './consumer.mjs';
import {streamLab} from './stream.mjs';
import {legacy} from './legacy.mjs';
import {setTimeout as sleep} from 'node:timers/promises';

const fresh=()=>mkdtempSync(join(tmpdir(),'dots-lab-'));
const clean=d=>rmSync(d,{recursive:true,force:true});
const watchdog=setTimeout(()=>{throw Error('test timed out');},150000);
async function faults(){
  const d=fresh(), f=fixture(d), s=await streamLab(f.hints);
  let c=await consumer(d,f);
  try{
    const check=async (q,expected)=>{const r=await q.response;assert.equal(r.status,expected);await r.text();};
    await check(s.post('server/discover',{},{authorization:'invalid'}),401);
    await check(s.post('server/discover',{},{origin:'https://wrong.invalid'}),403);
    await check(s.post('server/discover',{}, {'Mcp-Method':'resources/read'}),400);
    await check(s.post('subscriptions/listen',{notifications:{resourceSubscriptions:['cc-lab://other/ready']}}),400);
    assert.equal((await f.ask('?agent=dots&limit=5',null,'denied')).status,401);
    const bad=await s.post('server/discover',{},{},'1900-01-01').response;
    assert.equal(bad.status,400);
    const err=(await bad.json()).error;
    assert.equal(err.code,-32022);assert.deepEqual(err.data.supported,['2026-07-28']);
    const id=(await f.issue('different','run_task','muse')).id;
    assert.equal((await f.ack(id)).status,404);
    assert.equal(f.hints().length,0);
    let sub=await s.listen();
    f.state.onReady=()=>s.notify();
    s.notify(); await sub.next(); await c.drain();assert.equal(c.count(),0);
    await sub.close(); // offline arrival, > one page
    for(let i=0;i<8;i++){const k='batch'+i;c.approve(await f.issue(k),k);}
    sub=await s.listen();
    const ids=await s.read();
    assert.equal(ids.length,8);
    c.hints([ids[2]]);assert.equal(c.stats.gaps,1);
    c.hints(ids);c.hints(ids.toReversed());
    assert.throws(()=>c.hints([{...ids[0],id:'other'}]));
    c.close(); c=await consumer(d,f);
    assert.equal(c.db.prepare('SELECT seq FROM cursor').get().seq,8);
    await Promise.all([c.drain(),c.drain()]);
    assert.equal(c.count(),8);assert.equal(c.stats.gets,2);
    await c.drain(); assert.equal(c.count(),8);
    const first=ids[0].id;
    assert.equal((await f.result(first)).status,202);
    assert.equal((await f.result(first)).status,200);
    assert.equal((await f.result(first,'failed')).status,409);
    assert.equal((await f.ack(first)).status,409);
    for(const fault of ['ack-lost','admit-lost']){
      const x=await f.issue(fault);c.approve(x,fault);
      await sub.next(); c.hints(await s.read());await c.drain({fault});
      const expected=fault==='ack-lost'?'ack-intent':'launch-intent';
      assert.equal(c.row(x.id).state,expected);
      c.close();c=await consumer(d,f);
      await c.drain();assert.equal(c.row(x.id).state,'admitted');
      if(fault==='admit-lost')assert.equal(c.stats.submits,0);
    }
    assert.equal(c.count(),10);
    f.state.offset=31*60000;
    await c.drain(); await c.drain();assert.equal(c.count(),10);
    const unknown=await f.issue('before'); c.approve(unknown,'before');
    await c.drain({fault:'before-submit'});await c.drain();
    assert.equal(c.row(unknown.id).state,'launch-intent');assert.equal(c.count(),10);
    // Approval ends while the reply is unknown: reconcile by lookup only, never submit or ACK again.
    for(const [fault,state,added] of [['admit-lost','admitted',1],['ack-lost','blocked',0]]){
      const x=await f.issue('late-'+fault),before=c.count();c.approve(x,'late-'+fault);
      await c.drain({fault});
      c.db.prepare('DELETE FROM approvals WHERE id=?').run(x.id);
      const {submits,lookups}=c.stats;
      await c.drain();assert.equal(c.row(x.id).state,state);
      assert.equal(c.stats.submits,submits);assert(c.stats.lookups>=lookups+added);
      assert.equal(c.count(),before+added);
    }
    const revoked=await f.issue('revoke'); c.approve(revoked,'revoke');
    await c.drain({fault:'revoke'});assert.equal(c.row(revoked.id).state,'blocked');
    const wrong=await f.issue('wrong');c.approve(wrong,'different-input');
    const expired=await f.issue('expired');c.approve(expired,'expired',-100);
    await f.issue('triage','card_triage');
    const replay=await f.issue('batch0');c.approve(replay,'batch0');
    await c.drain();assert.equal(c.count(),11);
    assert.equal((await f.pending()).length,4);
    s.revoke();await check(s.post('server/discover'),401);
    const next=await f.issue('offline');c.approve(next,'offline');
    await c.drain(); assert.equal(c.count(),12);
    await f.issue('held');
    await c.drain();assert(c.stats.stalled>0);
    console.log('PASS bridge + POST/SSE: ACL, reconnect, 8 queued, cursor/reopen, duplicate + gap, ACK/result loss, requeue, expiry, deny, unknown launch, 5 held, fallback');
  }finally{s.close();c.close();f.db.close();clean(d);}
}

const ms=n=>Math.round(n*1000)/1000;
function summary(a){
  const b=[...a].sort((x,y)=>x-y),p=n=>ms(b[Math.ceil(n*b.length)-1]);
  return {n:a.length,p50:p(.5),p95:p(.95),max:p(1)};
}
const now=()=>performance.now();
async function until(t){while(t-now()>.25)await sleep(Math.max(1,Math.floor(t-now())));}
async function bench(mode){
  const d=fresh(),f=fixture(d),c=await consumer(d,f);
  const s=mode==='poll'?null:await streamLab(f.hints);
  const sub=await s?.listen(),rows=[];
  let times;
  f.state.onReady=()=>{times.saved=now();s?.notify();};
  const slots=180, period=100, start=now(), initial=process.cpuUsage();
  try{
    for(let i=0;i<slots;i++){
      const tick=start+(i+1)*period, busy=i%3!==2;
      if(busy){
        await until(tick-period+1+((i*37)%101)/100*(period-4));
        times={issue:now()};
        const receive=sub?.next().then(()=>{times.seen=now();});
        const k='job'+i,x=await f.issue(k);
        if(sub)await receive;
        c.approve(x,k);
        if(sub){
          c.hints(await s.read());
          await c.drain({times});
        }
      }
      await until(tick);
      if(mode!=='push'){
        if(busy&&!sub)times.seen=now();
        await c.drain({times});
        if(busy&&!sub)times.seen=times.fetched;
      }
      if(busy){
        const {issue,saved,seen,authorized,ack,admitted}=times;
        assert(issue<=saved && saved<=seen && seen<=authorized && authorized<=ack && ack<=admitted);
        rows.push({seq:i,issue_save:saved-issue,save_seen:seen-saved,save_fetched:times.fetched-saved,seen_auth:authorized-seen,
          auth_ack:ack-authorized,ack_admit:admitted-ack,save_admit:admitted-saved,total:admitted-issue});
      }
    }
    const elapsed=now()-start,cpu=process.cpuUsage(initial);
    assert.equal(c.count(),rows.length);
    const cpuMs=(cpu.user+cpu.system)/1000;
    console.log(JSON.stringify({mode,periodMs:period,slots,n:rows.length,wallMs:ms(elapsed),
      cpuMs:ms(cpuMs),cpuPct:ms(cpuMs/elapsed*100),...c.stats,streamSetupPosts:s?2:0,
      resourceReads:s?.reads??0,stagesMs:Object.fromEntries(Object.keys(rows[0]).slice(1).map(k=>[k,summary(rows.map(r=>r[k]))]))}));
    if(process.env.LAB_RAW==='1')for(const r of rows)console.log(JSON.stringify({mode,...r}));
  }finally{await sub?.close();s?.close();c.close();f.db.close();clean(d);}
}
try{
  await legacy();console.log('PASS SDK 1.30.0 legacy subscribe / tools-only fallback');
  await faults();
  if(process.argv.includes('--bench'))for(const m of ['poll','push','hybrid'])await bench(m);
}finally{clearTimeout(watchdog);}
