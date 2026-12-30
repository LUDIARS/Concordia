// In-process contract fixture. Do not import a product bootstrap or a real logging backend.
import { registerHooks } from 'node:module';
import { readFileSync } from 'node:fs';
import { randomBytes } from 'node:crypto';
import { DatabaseSync } from 'node:sqlite';
import { Hono } from 'hono';
import assert from 'node:assert/strict';
process.env.NODE_ENV = 'test';
registerHooks({
  resolve(spec, ctx, next) {
    if (spec.endsWith('/shared/vestigium.js'))
      return {shortCircuit:true, url:'data:text/javascript,export function vgWrite(){}'};
    return next(spec,ctx);
  }
});
const {registerAgentInstructionsRoute} = await import('../../src/api/agent-instructions.ts');
const {InstructionService} = await import('../../src/agent-instructions/instruction-service.ts');
const {SqliteAgentInstructionStore} = await import('../../src/db/agent-instructions-repo.ts');
const {createInstructionAccessGate} = await import('../../src/agent-instructions/public-access.ts');
const {readInstructionIntakeToken} = await import('../../src/agent-instructions/instruction-token.ts');
const schema = readFileSync(new URL('../../src/db/schema.ts',import.meta.url),'utf8')
  .match(/CREATE TABLE IF NOT EXISTS agent_instructions \([\s\S]*?ON agent_instructions\(agent, status, created_at\);/)[0];

export function fixture(dir) {
  const db = new DatabaseSync(dir+'/cc.sqlite');
  db.exec('PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL;');
  db.exec(schema);
  // Test-only transactional outbox, scoped to one destination. Never store payload in the hint.
  db.exec(`CREATE TABLE agent_instruction_requeue_counts(jst_date TEXT PRIMARY KEY,count INTEGER);
    CREATE TABLE hints(seq INTEGER PRIMARY KEY AUTOINCREMENT,id TEXT NOT NULL);
    CREATE TRIGGER queued AFTER INSERT ON agent_instructions
    WHEN NEW.agent='dots' AND NEW.status='pending' BEGIN INSERT INTO hints(id) VALUES(NEW.id); END;
    CREATE TRIGGER redelivered AFTER UPDATE OF status ON agent_instructions
    WHEN NEW.agent='dots' AND OLD.status='acked' AND NEW.status='pending'
    BEGIN INSERT INTO hints(id) VALUES(NEW.id); END;`);
  const tx = {kind:'sqlite',query:(s,p=[])=>db.prepare(s).all(...p),exec:(s,p=[])=>db.prepare(s).run(...p)};
  const port={...tx,async transaction(fn){
    db.exec('BEGIN IMMEDIATE');
    try { const out=await fn(tx); db.exec('COMMIT'); return out; }
    catch(e){db.exec('ROLLBACK');throw e;}
  }};
  const state={onReady:null,offset:0};
  const service=new InstructionService({store:new SqliteAgentInstructionStore(port),
    now:()=>new Date(Date.now()+state.offset), events:e=>{
      if(e.agent==='dots' && ['registered','requeued'].includes(e.kind))state.onReady?.(e.id);
    }});
  const app=new Hono(), host='fixture.invalid', key=randomBytes(32).toString('hex');
  registerAgentInstructionsRoute(app,{service,access:createInstructionAccessGate({
    publicHost:host,readToken:()=>readInstructionIntakeToken(()=>key)})});
  const base='/v1/instructions';
  const ask=async(path,body,mode='dots')=>{
    const headers=mode==='local'?{host:'127.0.0.1'}:{host,...(mode==='dots'?{'x-excubitor-token':key}:{})};
    const res=await app.request(base+path,{headers:{...headers,'content-type':'application/json'},
      ...(body?{method:'POST',body:JSON.stringify(body)}:{})});
    return {status:res.status,...await res.json()};
  };
  return {state,db,ask,
    async issue(tag,type='run_task',agent='dots') {
      const r=await ask('',{agent,type,title:'fixture',body:'SYNTHETIC',params:{dedupe_key:tag}},'local');
      assert.equal(r.status,201, JSON.stringify(r.error));
      return r.data.instruction;
    },
    async pending(){const r=await ask('?agent=dots&limit=5');assert.equal(r.status,200);return r.data.instructions;},
    ack:(id,agent='dots')=>ask('/'+encodeURIComponent(id)+'/ack',{agent}),
    result:(id,status='done')=>ask('/'+encodeURIComponent(id)+'/result',{agent:'dots',status,summary:'fixture'}),
    hints:()=>db.prepare('SELECT id,seq FROM (SELECT id,seq FROM hints ORDER BY seq DESC LIMIT 128) ORDER BY seq').all()
  };
}
