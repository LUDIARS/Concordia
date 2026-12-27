import {DatabaseSync} from 'node:sqlite';
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';

const digest=x=>createHash('sha256').update(JSON.stringify(x)).digest('hex');
const fingerprint=x=>digest([x.id,x.type,x.title,x.body,x.params]);
export async function consumer(dir,f) {
  const {submitCloudWork}=await import('../../src/cloud-work/submission.ts');
  const db=new DatabaseSync(dir+'/dots.sqlite');
  db.exec(`PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL; CREATE TABLE IF NOT EXISTS cursor(seq INTEGER); INSERT INTO cursor SELECT 0 WHERE NOT EXISTS(SELECT 1 FROM cursor);
    CREATE TABLE IF NOT EXISTS hints(seq INTEGER PRIMARY KEY,id TEXT);
    CREATE TABLE IF NOT EXISTS jobs(id TEXT PRIMARY KEY,k TEXT UNIQUE,fp TEXT,state TEXT,remote TEXT);
    CREATE TABLE IF NOT EXISTS approvals(id TEXT PRIMARY KEY,fp TEXT,expires INTEGER);`);
  // Independent, synthetic admission service. No code/workflow supplied by the notification.
  const cloud=new DatabaseSync(dir+'/mock.sqlite');
  cloud.exec('PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL; CREATE TABLE IF NOT EXISTS receipts(k TEXT PRIMARY KEY, fp TEXT, remote TEXT)');
  const row=id=>db.prepare('SELECT * FROM jobs WHERE id=?').get(id);
  const stamp=(id,state)=>db.prepare('UPDATE jobs SET state=? WHERE id=?').run(state,id);
  const allowed=(id,fp)=>!!db.prepare('SELECT 1 FROM approvals WHERE id=? AND fp=? AND expires>?').get(id,fp,Date.now());
  const stats={gets:0,empty:0,lookups:0,submits:0,stalled:0,gaps:0};
  let busy=false;
  function hints(list) {
    db.exec('BEGIN IMMEDIATE');
    try {
      let high=db.prepare('SELECT seq FROM cursor').get().seq;
      for(const {id,seq} of list) {
        const old=db.prepare('SELECT id FROM hints WHERE seq=?').get(seq);
        if(old){assert.equal(old.id,id);continue;}
        if(seq<=high)continue;
        if(seq!==high+1){stats.gaps++;break;} // do not advance across a hole
        db.prepare('INSERT INTO hints VALUES(?,?)').run(seq,id);
        high=seq;
      }
      db.prepare('UPDATE cursor SET seq=?').run(high); // durable inbox position, never execution proof
      db.exec('COMMIT');
    } catch(e){db.exec('ROLLBACK');throw e;}
  }
  async function progress(j,fault,times) {
    const {id,k,fp}=j;
    // An expired approval forbids new effects. The outcome of an earlier launch must stay readable.
    if(j.state==='ack-intent'){
      if(!allowed(id,fp))return stamp(id,'blocked');
      const a=await f.ack(id);
      if(fault==='ack-lost')return;
      if(![200,202].includes(a.status)||a.data.instruction.status!=='acked'||a.data.instruction.id!==id)
        return stamp(id,'blocked');
      times.ack=performance.now();
      if(fault==='revoke')db.prepare('DELETE FROM approvals WHERE id=?').run(id);
      if(!allowed(id,fp))return stamp(id,'blocked');
      // submitCloudWork reserves durably below.
    }
    let receipt;
    if(j.state==='launch-intent'){
      stats.lookups++;
      receipt=cloud.prepare('SELECT * FROM receipts WHERE k=?').get(k);
      if(!receipt)return; // unknown: query again later, never blindly retry
    }else{
      const r=await submitCloudWork({
        attemptId:fp,taskReference:'actio:lab',provider:'codex-cloud',environmentId:'synthetic',
        instruction:'synthetic fixture',sourceRevision:'a'.repeat(40),standardHosted:true,gpuRequired:false,
        gpuVerified:false,sourceAvailable:true,artifactTransferReady:true,eligibility:{
          repositoryBytes:1234,environmentPreparable:true,requiresLargeProjectClone:false,
          computeIntensiveArtifactGeneration:true,requiresLlmGuidance:true}
      },{
        reserve: async()=>allowed(id,fp)&&db.prepare("UPDATE jobs SET state='launch-intent' WHERE id=? AND state='ack-intent'").run(id).changes===1,
        recordReceipt:async(_,v)=>{if(v.state==='submitted')
          db.prepare("UPDATE jobs SET remote=? WHERE id=?").run(v.remoteId,id);}
      },{
        provider:'codex-cloud',submit:async()=>{
          if(fault==='before-submit')throw Error('offline');
          stats.submits++;
          cloud.prepare('INSERT OR IGNORE INTO receipts VALUES(?,?,?)').run(k,fp,'mock-'+id);
          if(fault==='admit-lost')throw Error('reply lost');
          return {state:'submitted',remoteId:'mock-'+id};
        }
      });
      if(r.state!=='submitted')return;
      receipt=cloud.prepare('SELECT * FROM receipts WHERE k=?').get(k);
      assert.equal(receipt.remote,r.remoteId);
    }
    assert.equal(receipt.fp,fp);
    db.prepare("UPDATE jobs SET state='admitted',remote=? WHERE id=?").run(receipt.remote,id);
    times.admitted=performance.now();
  }
  async function drain({fault='',times={}}={}){
    // One serialized worker for both sources, only synthetic fixed-action run_task.
    if(busy)return;
    busy=true;
    try{
      for(const j of db.prepare("SELECT * FROM jobs WHERE state IN ('ack-intent','launch-intent')").all())
        await progress(j,fault,times);
      for(let batch=0;batch<32;batch++){
        const items=await f.pending();
        stats.gets++;
        if(items.length && times.issue)times.fetched=performance.now();
        if(!items.length)stats.empty++;
        let changed=0;
        for(const x of items){
          const fp=fingerprint(x),k=x.params.dedupe_key;
          if(x.type!=='run_task'||typeof k!=='string'||!k||!allowed(x.id,fp))continue;
          const prev=row(x.id);
          if(prev){
            if(prev.state==='admitted' && prev.fp===fp)await f.ack(x.id); // 30-min requeue
            continue;
          }
          if(!db.prepare("INSERT OR IGNORE INTO jobs VALUES(?,?,?,'ack-intent',NULL)").run(x.id,k,fp).changes)continue;
          times.authorized=performance.now();
          await progress(row(x.id),fault,times);
          changed++;
        }
        if(items.length<5)break;
        if(!changed){stats.stalled++;break;}
      }
    }finally{busy=false;}
  }
  return {db,stats,row,hints,drain,
    approve(ins,key,life=60000){
      const fp=fingerprint({id:ins.id,type:'run_task',title:'fixture',body:'SYNTHETIC',params:{dedupe_key:key}});
      db.prepare('INSERT OR REPLACE INTO approvals VALUES(?,?,?)').run(ins.id,fp,Date.now()+life);
    },
    count:()=>cloud.prepare('SELECT count(*) n FROM receipts').get().n,
    close(){cloud.close();db.close();}
  };
}
