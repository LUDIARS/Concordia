// 管制ビューを見せる試験用のサーバーを起動し、子・Revisor・Nexus が送ったことにする物を入れる。control_view.mjs と control_view_demo.mjs が使う。
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {readFileSync} from 'node:fs';
import {createInterface} from 'node:readline';

export const office = 'concordia_worker_office', builder = 'concordia_worker_builder';
export const minute = 60_000;
export const iso = ms => new Date(ms).toISOString();
const versions = {reviewPolicyVersion:'p1',testDefinitionVersion:'t1'};
export const pull = (number,change={}) => ({repository:'Example/Free',number,title:'題 '+number,status:'open',checkStatus:'test_ok',headSha:'a'.repeat(40),baseRef:'main',reviewedHeadSha:'a'.repeat(40),attemptId:'job-'+number,
	stages:['tests'],tests:[{name:'unit',status:'passed',durationMs:1200}],decision:{state:'needs_human',riskScore:'12',riskThreshold:'15'},reasonCount:0,advisoryCount:0,
	reviewBasis:{attemptId:'job-'+number,headSha:'a'.repeat(40),...versions,reusedStages:[]},basisInForce:{...versions,decisionPolicyVersion:'d1'},...change});

export async function startHost(program) {
	const host = spawn(program,['--live'],{stdio:['pipe','pipe','inherit']});
	const port = await new Promise((done,fail)=>{createInterface({input:host.stdout}).once('line',done); host.once('exit',()=>fail(new Error('the host did not start')));});
	const base = 'http://127.0.0.1:'+port;
	const headers = {'content-type':'application/json','sec-fetch-site':'same-origin','x-concordia-admin-token':'test-token'};
	const post = async (path,body)=>{
		const reply = await fetch(base+'/v1/ana/'+path,{method:'POST',headers,body:JSON.stringify(body)});
		const data = await reply.json();
		assert.equal(reply.status,200,JSON.stringify(data));
		assert.equal(data.error,undefined,JSON.stringify(data));
		return data;
	};
	let sequence = {};
	// 子が送る封筒。epoch ごとに番号を続ける
	const send = async (epoch,kind,items,{worker=office,source='revisor',at=Date.now(),skip=0}={})=>{
		sequence[epoch] = (sequence[epoch]||0)+1+skip;
		const answer = await post('test-control',{envelope:{schemaVersion:1,environmentId:worker,workerId:worker,generation:1,source,epoch,sequence:sequence[epoch],kind,observedAt:iso(at),...(items && {items}),...(kind==='snapshot' && {part:1,last:true})}});
		assert.equal(answer.accepted,skip===0,JSON.stringify(answer));
		return answer;
	};
	const pulls = rows => rows.map(body=>({subject:'local-pr/'+body.number,subjectVersion:body.headSha,revision:iso(Date.now()-body.number*1000),body}));
	// 人が確かめる 1 工程の流れを登録して、実行を 1 つ始める。判断待ちで止まる
	const startRun = async title => {
		const saved = await post('workflows',JSON.parse(readFileSync(new URL('./fixtures/control/person.json',import.meta.url),'utf8')));
		const digest = saved.version.digest, flow = saved.workflow.uid;
		await post('workflows/'+flow+'/activate',{rev:1,digest});
		return (await post('runs',{project:'p1',flow,flowDigest:digest,startKey:'one',title,inputs:{target:'demo'}})).run;
	};
	const stop = ()=>{host.stdin.write('\n'); return new Promise(done=>host.once('exit',done));};
	return {base,post,send,pulls,startRun,stop};
}
// 判定の 1 件
export const judged = (sequence,evaluationId,decision,severity) => ({eventId:'e'+sequence,evaluationId,ruleId:'rule-'+sequence,sequence,observedAt:iso(Date.now()),severity,decision,summary:'決まった文',evidenceRef:null});
