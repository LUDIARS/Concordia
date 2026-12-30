import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
const parse=file=>readFileSync(new URL('./evidence/'+file+'.log',import.meta.url),'utf8')
  .split('\n').filter(x=>x.startsWith('{')).map(x=>JSON.parse(x));
function verify(set,n){
  const groups=set.filter(r=>r.stagesMs);
  assert.equal(groups.length,n);
  for(const group of groups){
    const rows=set.filter(r=>!r.stagesMs&&r.mode===group.mode&&r.location===group.location&&r.first===group.first);
    assert.equal(rows.length,group.n);
    assert.equal(new Set(rows.map(r=>r.chain??r.seq)).size,rows.length);
    for(const [k,v] of Object.entries(group.stagesMs)){
      const a=rows.map(r=>r[k]).sort((a,b)=>a-b);
      assert(a.every(x=>Number.isFinite(x)&&x>=0));
      for(const p of [50,95])assert(Math.abs(v['p'+p]-a[Math.ceil(p*a.length/100)-1])<.000501);
    }
    for(const r of rows){
      if(group.mode){
        assert(Math.abs(r.total-r.issue_save-r.save_seen-r.seen_auth-r.auth_ack-r.ack_admit)<1e-5);
        assert(Math.abs(r.save_admit-r.total+r.issue_save)<1e-5);
      }else assert(Math.abs(r.save_resume-r.save_send-r.send_receive-r.receive_verified-r.verified_resume)<1e-5);
    }
  }
}
verify(parse('dispatch'),3);
verify(parse('return'),4);
console.log('PASS raw stage sums, sample counts, unique ids and p50/p95 in 7 groups');
