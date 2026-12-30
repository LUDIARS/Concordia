// Contract model, no actual credential issuance or cryptographic implementation.
import assert from 'node:assert/strict';
const now0=1000;
let now=now0, available=true, active=true, consent=3, generation=4, approved=true;
const allow=b=>{if(!b) throw Error('denied');};
const scope={source:'cc-fixture',target:'fixture',audience:'fixture-a',tenant:'t',project:'p',
  person:'p1',session:'s',location:'local',model:'m',run:'r',step:'s',flow:'f',rev:1,
  digest:'synthetic',operation:'build.read',inputs:'sample',approval:'a',approvalRev:2,key:'k'};
const grants=new Map(),attempts=new Set(),receipts=new Map(),audit=[];
function issue(requestId,ctx=scope,sessionEnds=60000) {
  allow(active && available && approved && sessionEnds>now && !attempts.has(requestId));
  attempts.add(requestId);
  const ref=Symbol('synthetic');
  grants.set(ref,{ctx:{...ctx},generation,consent,expires:Math.min(sessionEnds,now+30000)});
  return ref;
}
function receive(ref,ctx,verified=true,acl=true,lost=false){
  const g=grants.get(ref);
  allow(verified && acl && approved && available && active && g && now<g.expires);
  allow(g.generation===generation && g.consent===consent);
  assert.deepEqual(ctx,g.ctx);
  grants.delete(ref);
  if(lost)return 'unknown';
  if(receipts.has(ctx.key)){
    assert.deepEqual(receipts.get(ctx.key),ctx);return 'existing';
  }
  receipts.set(ctx.key,{...ctx});
  audit.push({run:ctx.run,step:ctx.step,target:ctx.target,operation:ctx.operation,decision:'accepted',at:now});
  return 'accepted';
}
const ref=issue('a');
assert.throws(()=>issue('a'));
for(const k of Object.keys(scope))assert.throws(()=>receive(ref,{...scope,[k]:'different'}));
assert.throws(()=>receive(ref,scope,false));
assert.throws(()=>receive(ref,scope,true,false));
approved=false;assert.throws(()=>receive(ref,scope));approved=true;
available=false;assert.throws(()=>receive(ref,scope));available=true;
assert.equal(receive(ref,scope),'accepted');
assert.throws(()=>receive(ref,scope));
assert.equal(receive(issue('retry'),scope),'existing');
const earlier=issue('short',scope,now+5);
now+=5;assert.throws(()=>receive(earlier,scope));
const timeout=issue('timeout');now+=30000;assert.throws(()=>receive(timeout,scope));
const stale=issue('rotation');generation++;assert.throws(()=>receive(stale,scope));
const revoked=issue('revoked');active=false;assert.throws(()=>receive(revoked,scope));active=true;
const outdated=issue('consent');consent++;assert.throws(()=>receive(outdated,scope));
const cloud={...scope,location:'cloud',run:'r2',key:'k2'};
const unknown=issue('gap',cloud);
assert.equal(receive(unknown,cloud,true,true,true),'unknown');
assert.throws(()=>receive(unknown,cloud));
assert(!receipts.has(cloud.key)); // reconcile instead of retrying
assert.equal(audit.length,1);
assert.deepEqual(Object.keys(audit[0]),['run','step','target','operation','decision','at']);
console.log('PASS synthetic Cr model:',Object.keys(scope).length,'bound fields, one-use, ACL, approval, session expiry, 30s, revocation, rotation, consent, outage, ambiguous consumption, minimal audit');
