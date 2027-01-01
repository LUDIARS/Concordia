// Domain: session-runs
// Linux only. node worker_control.mjs <concordia> <concordia-worker>
// Real parent and worker. Synthetic launcher/runner call the product's worker door.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { createHash, randomBytes } from 'node:crypto';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { once } from 'node:events';
import { join, resolve } from 'node:path';
import http from 'node:http';
import https from 'node:https';
import { setTimeout as sleep } from 'node:timers/promises';
import { free_port } from './cernere.mjs';
import { ask_worker, Entrance, listening } from './worker_fixture.mjs';

process.umask(0o077);
const dir = mkdtempSync(join(process.env.TMPDIR || '/tmp','cc-control-'));
const [parent, worker] = process.argv.slice(2).map(x => resolve(x));
const hash = data => createHash('sha256').update(data).digest('hex');
const random = () => randomBytes(32).toString('hex');
const admin = random(), site = 'head-office', endpoint = join(dir, 'worker.sock');
const localKeys = process.argv[4] === '--local-secrets';
const auth = {'x-concordia-admin-token':admin};
const port = await free_port(), gate = await free_port(), federation = await free_port();
const began = performance.now();
const children = [], logs = [], secrets = [admin];
const record = (event, data={}) => console.log(JSON.stringify({event, utc:new Date().toISOString(), ms:Math.round(performance.now()-began), ...data}));
const start = (label, program, env) => {
  const child = spawn(program, [], {cwd:dir, env:{PATH:'/usr/bin:/bin', HOME:dir, ...env}, stdio:['ignore','pipe','pipe']});
  children.push(child);
  for (const stream of [child.stdout,child.stderr]) stream.on('data', d=>logs.push(d.toString()));
  record(label,{pid:child.pid,sha256:hash(readFileSync(program))});
  child.on('exit',(code,signal)=>record(label+' stopped',{code,signal,pid:child.pid}));
};
async function until(stage, fn) {
  const end = performance.now()+35000;
  while (performance.now()<end) {
    if (children.some(c=>c.exitCode!==null || c.signalCode)) throw Error(stage+' child exit');
    try { if (await fn()) return; } catch (e) {
      if (!['ECONNREFUSED','ENOENT'].includes(e.cause?.code || e.code)) throw e;
    }
    await sleep(180);
  }
  throw Error(stage+' timeout');
}
const request = async (path, data, headers=auth, expected=200) => {
  // Use the non-browser management client. fetch adds Sec-Fetch-Mode.
  const r = await new Promise((ok,bad)=>http.request({host:'127.0.0.1',port,path,method:data?'POST':'GET',
    headers:{...headers,'content-type':'application/json'},signal:AbortSignal.timeout(5000)},ok)
    .on('error',bad).end(JSON.stringify(data)));
  const body = Buffer.concat(await r.toArray()).toString();
  if (r.statusCode!==expected) throw Error(path.split('/').slice(0,5).join('/')+' status '+r.statusCode);
  return body?JSON.parse(body):null;
};
const control = (op,data,headers,code)=>request('/v1/admin/worker-tokens/control/'+op,data,headers,code);
let entrance;
try {
  mkdirSync(join(dir,'epoch')); mkdirSync(join(dir,'db'));
  entrance = await new Entrance(dir,gate,false).open();
  const box = randomBytes(32).toString('base64'), runSecret=random();
  secrets.push(box,runSecret);
  start('parent',parent,{CONCORDIA_MODE:'org',CONCORDIA_HOST:'127.0.0.1',CONCORDIA_PORT:String(port),
    CONCORDIA_DB_CREATE:'1',CONCORDIA_DB_PATH:join(dir,'db/cc.db'),...(localKeys ? {CONCORDIA_LOCAL_SECRETS_DIR:join(dir,'keys')}
      : {CONCORDIA_SECRET_KEY:box,CONCORDIA_ADMIN_TOKEN:admin,CONCORDIA_SESSION_RUN_SECRET:runSecret}),
    CONCORDIA_FEDERATION_LISTEN:'1',CONCORDIA_FEDERATION_LISTEN_HOST:'127.0.0.1',CONCORDIA_FEDERATION_LISTEN_PORT:String(federation),
    CONCORDIA_SESSION_RUNS:'1',CONCORDIA_SESSION_RUN_EPOCH_PATH:join(dir,'epoch/epoch.json'),
    CONCORDIA_WORKER_GATE_URL:entrance.url,CONCORDIA_WORKER_GATE_PORT:String(gate),CONCORDIA_LOCAL_WORKER_ENROLLMENT:'1'});
  if (localKeys) {
    await until('keys',async()=>existsSync(join(dir,'keys/parent.keys')));
    const slots = readFileSync(join(dir,'keys/parent.keys'),'utf8').split('\n').slice(2,5);
    if (slots.length !== 3 || slots.some(x=>!/^[0-9a-f]{64}$/.test(x))) throw Error('key store');
    secrets.push(...slots);
    auth['x-concordia-admin-token'] = slots[0];
  }
  await until('parent',async()=>Boolean((await request('/v1/session-runs/ledger')).ledgerEpoch));
  const epoch=(await request('/v1/session-runs/ledger')).ledgerEpoch;
  const binds=listening(children[0].pid);
  assert.equal(binds.length,3);
  assert.ok(binds.every(addr=>addr.startsWith('0100007F:')));
  record('ready',{port,gate,federation,tls:entrance.port,cr:false,binds});
  const siteToken=(await request('/v1/federation/sites',{site_id:site},auth,201)).token;
  secrets.push(siteToken);
  await control('issue',{site},{},403);
  await control('issue',{site},{...auth,origin:'https://localhost'},403);
  await control('issue',{site,thinking:true},auth,403);
  await control('issue',{site},{...auth,'x-forwarded-for':'127.0.0.1'},403);
  await request('/v1/admin/worker-tokens',{worker:'concordia_worker_test',sites:[site],days:1},auth,403);
  const {worker:name,token}=await control('issue',{site});
  assert.match(name,/^concordia_worker_ctl_[0-9a-f]{24}$/);
  secrets.push(token);
  const probe=(id,bearer)=>new Promise((ok,bad)=>{
    const r=https.request(entrance.url+'/worker/'+id+'/call',{family:4,method:'POST',ca:readFileSync(entrance.ca),
      headers:{authorization:'Bearer '+bearer,'x-concordia-worker':id,'content-type':'application/json'}},res=>{res.resume();ok(res.statusCode)});
    r.on('error',bad);r.setTimeout(5000,()=>r.destroy(Error('probe timeout')));
    r.end(JSON.stringify({v:2,id:'test',call:'hello',params:{}}));
  });
  assert.equal(await probe(name,token),200);
  assert.equal(await probe('concordia_worker_wrong',token),403);
  assert.equal(await probe(name,'ccw_'+randomBytes(32).toString('base64url')),401);
  record('control authenticated; wrong id 403; wrong bearer 401; forwarded and unsigned enrollment denied',{name});
  const credential=(await request('/v1/admin/session-runs/targets',{schemaVersion:1,id:site,provider:'worker',environmentId:name,launcherSite:site})).exchangeCredential;
  secrets.push(credential);
  await request('/v1/admin/session-runs/targets/'+site+'/state',{verified:true});
  const exe='/usr/bin/printf', executableSha256=hash(readFileSync(exe));
  const workflow={id:'flow-ok',version:'1',definitionHash:hash('definition 1')};
  await request('/v1/admin/session-runs/workflows',{schemaVersion:1,...workflow,name:'ok',contract:'personal',ownerWork:true,
    limits:{maxConcurrent:1,maxPerDay:3,maxConsecutiveFailures:2},operations:[{service:'e2e',operation:'ok',kind:'one-shot',profiles:['cpu'],
    targets:[site],inputKeys:['name'],timeLimitSec:60,cleanupSec:10,automatic:true,effects:[],requires:{executableSha256,place:'e2e'},
    eligibility:{repositoryBytes:1000,standardEnvironment:true,largeDependencyClone:false,heavyWork:false,needsLlm:false,capture:true}}]});
  const order={schemaVersion:1,idempotencyKey:'one-frame',ledgerEpoch:epoch,requester:'owner',workflow,service:'e2e',operation:'ok',profile:'cpu',target:site,input:{name:'capture-frame'}};
  const submit=async()=> (await request('/v1/session-runs',order)).run;
  const {requestId}=await submit();
  assert.ok(requestId);
  assert.equal((await submit()).requestId,requestId);
  record('request deduplicated',{requestId});
  const before=entrance.calls;
  start('worker',worker,{CONCORDIA_WORKER_ENDPOINT:endpoint,CONCORDIA_WORKER_STATE_PATH:join(dir,'worker.db'),
    CONCORDIA_WORKER_EXCHANGE_CREDENTIAL:credential,CONCORDIA_WORKER_NAME:name,CONCORDIA_WORKER_CONTROL_URL:entrance.url,
    CONCORDIA_WORKER_TOKEN:token,SSL_CERT_FILE:entrance.ca});
  const door=async(call,body,proof)=>{
    const r=await ask_worker(endpoint,{call,site,token:siteToken,body:JSON.stringify(body),proof});
    if(r.status!==200) throw Error('door '+call+' status '+r.status);
    return r.body;
  };
  await until('worker',async()=>existsSync(endpoint)&&(await door('status')).ok);
  assert.deepEqual(listening(children[1].pid),[]);
  record('no worker TCP listener');
  let row;
  await until('reservation',async()=>{row=(await door('reserved')).reserved[0];return !!row});
  const {attemptId}=row;
  assert.ok(attemptId);
  assert.ok(entrance.calls>before);
  assert.equal((await door('status')).control.route,'https');
  record('HTTPS short poll acquired work',{attemptId,calls:entrance.calls-before});
  const launch={schemaVersion:1};
  for(const k of ['attemptId','ledgerEpoch','workflowVersion','service','operation','profile','target','requestHash'])launch[k]=row[k];
  assert.equal((await door('launch',launch)).granted,true);
  assert.equal((await door('launch',launch)).reason,'already_launched');
  const receipt={schemaVersion:1,attemptId,result:'accepted',remoteId:'synthetic-1'};
  assert.equal((await door('receipt',receipt)).recorded,true);
  record('ACK and duplicate launch rejected',{attemptId});
  entrance.allow_sockets(true);
  const wss=async()=> (await door('status')).control.route==='wss';
  await until('wss',wss);
  const upgraded=entrance.upgrades;
  entrance.cut();
  await until('disconnect',async()=>!(await wss()));
  entrance.mend();
  await until('reconnect',async()=>entrance.upgrades>upgraded && await wss());
  assert.equal((await door('launch',launch)).reason,'already_launched');
  record('WSS reconnected; duplicate still refused',{upgrades:entrance.upgrades});
  const claim=await door('claim',{schemaVersion:1,contractVersion:'cc-session-run/1',attemptId,ledgerEpoch:epoch,nonce:randomBytes(32).toString('base64url'),describe:{executableSha256,place:'e2e'}});
  assert.equal(claim.granted,true);
  secrets.push(claim.key);
  // The ledger admits a light non-LLM job only for capture. Capture one synthetic PPM frame.
  const frame='P3\n1 1\n255\n1 2 3\n';
  const job=spawn(exe,['%s',frame],{env:{},cwd:dir,stdio:['ignore','pipe','ignore']});
  const pixels=job.stdout.toArray();
  const [exitCode]=await once(job,'exit');
  assert.equal(exitCode,0);
  const captured=Buffer.concat(await pixels);
  assert.equal(captured.toString(),frame);
  record('synthetic frame captured',{pid:job.pid,exitCode,sha256:hash(captured)});
  const end={schemaVersion:1,attemptId,outcome:'succeeded',productStarted:true,exitCode,cleanup:{state:'clean',remaining:0},finishedAt:new Date().toISOString()};
  assert.equal((await door('finish',end,claim.key)).status,'accepted');
  assert.equal((await door('finish',end,claim.key)).status,'duplicate');
  const final=(await request('/v1/session-runs/requests/'+requestId)).run;
  assert.equal(final.state,'succeeded');
  record('parent result and duplicate result',{requestId,state:final.state});
  const rotated=await control('rotate',{worker:name});
  secrets.push(rotated.token);
  assert.equal(await probe(name,rotated.token),200);
  await control('revoke',{worker:name});
  await until('revoked',async()=>!await wss());
  for (const value of [token,rotated.token]) assert.equal(await probe(name,value),401);
  record('rotation and revocation passed');
} catch(e) {
  record('failed',{type:e.code || e.name,reason:/^(?:[a-z /-]+ (?:child exit|timeout|status [0-9]{3})|\/v1\/[a-z/-]+ status [0-9]{3})$/.test(e.message)?e.message:'check failed',line:e.stack?.match(/worker_control.mjs:(\d+)/)?.[1]});
  process.exitCode=1;
} finally {
  for(const p of children.reverse()) if(p.exitCode===null && !p.signalCode){
    const done=once(p,'exit');p.kill('SIGTERM');
    const timer=setTimeout(()=>p.kill('SIGKILL'),10000);
    await done;clearTimeout(timer);
  }
  entrance?.close();
  rmSync(dir,{recursive:true,force:true});
  const leaks=secrets.some(s=>s && logs.join('').includes(s));
  record('cleanup',{leaks,remaining:children.filter(p=>p.exitCode===null && !p.signalCode).length});
  if(leaks || children.some(p=>p.exitCode!==0))process.exitCode=1;
}
