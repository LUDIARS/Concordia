// 管制ビューの画面: 本物の口・写し・判定の台帳と、画面の本物のスクリプトを通す。子・Revisor・時計は試験の物。ブラウザーは使わないので、見た目 (幅・折り返し) は確かめない。
// 使い方: node native/tests/ana/control_view.mjs <concordia_ana_studio_test_host>
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {readFileSync} from 'node:fs';
import {createInterface} from 'node:readline';
import {test} from 'node:test';
import {openPage} from './tiny_dom.mjs';

const office = 'concordia_worker_office', builder = 'concordia_worker_builder';
const minute = 60_000;
const iso = ms => new Date(ms).toISOString();
const versions = {reviewPolicyVersion:'p1',testDefinitionVersion:'t1'};
const pull = (number,change={}) => ({repository:'Example/Free',number,title:'題 '+number,status:'open',checkStatus:'test_ok',headSha:'a'.repeat(40),baseRef:'main',reviewedHeadSha:'a'.repeat(40),attemptId:'job-'+number,
	stages:['tests'],tests:[{name:'unit',status:'passed',durationMs:1200}],decision:{state:'needs_human',riskScore:'12',riskThreshold:'15'},reasonCount:0,advisoryCount:0,
	reviewBasis:{attemptId:'job-'+number,headSha:'a'.repeat(40),...versions,reusedStages:[]},basisInForce:{...versions,decisionPolicyVersion:'d1'},...change});

async function start() {
	const host = spawn(process.argv[2],['--live'],{stdio:['pipe','pipe','inherit']});
	const port = await new Promise((done,fail)=>{createInterface({input:host.stdout}).once('line',done); host.once('exit',()=>fail(new Error('the host did not start')));});
	const base = 'http://127.0.0.1:'+port;
	const headers = {'content-type':'application/json','sec-fetch-site':'same-origin','x-concordia-admin-token':'test-token'};
	const post = async (path,body)=>{
		const reply = await fetch(base+'/v1/ana/'+path,{method:'POST',headers,body:JSON.stringify(body)});
		const data = await reply.json();
		assert.equal(reply.status,200,JSON.stringify(data));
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
	const open = async ()=>{
		const html = await (await fetch(base+'/ana/workflows')).text();
		const page = openPage(base);
		const script = html.slice(html.indexOf('>',html.lastIndexOf('<script'))+1,html.lastIndexOf('</script>'));
		new Function(...Object.keys(page.globals),script)(...Object.values(page.globals));
		const button = (name,within=page.document) => within.querySelectorAll('button').find(b=>b.textContent===name);
		const until = async (look,what)=>{
			for (let i=0;i<200;++i) {const found = look(); if (found) return found; await new Promise(r=>setTimeout(r,25));}
			throw new Error('画面に出ない: '+what+'\n'+page.document.textContent.slice(0,2000));
		};
		const press = async (name,within) => (await until(()=>button(name,within),name)).click();
		return {...page,button,until,press,text:()=>page.document.getElementById('studio').textContent,card:number=>page.document.querySelector('[data-review="local-pr/'+number+'"]'),
			async enter() {
				await press('本人の確認');
				page.document.querySelector('[aria-label="管理トークン"]').value = 'test-token';
				await press('確認する');
				await press('管制ビュー');
				await until(()=>page.document.querySelector('h1')?.textContent==='管制ビュー','管制ビュー');
			},
			async pick(label,value) {const node = page.document.querySelector('[aria-label="'+label+'"]'); node.value=value; node.onchange();},
			async read(what,look) {await press('再読込'); await until(look,what);}};
	};
	return {base,host,post,send,pulls,open,stop:()=>{host.stdin.write('\n'); return new Promise(done=>host.once('exit',done));}};
}
const mark = (node,label) => node.querySelectorAll('.mark').find(m=>m.textContent===label);

test('管制ビュー',{timeout:120_000},async t=>{
	const world = await start();
	try {
		const page = await world.open();
		await page.enter();

		await t.test('受ける設定でない時と、一度も届いていない時は、0 件とも無事とも言わない',async ()=>{
			assert.match(page.text(),/子から届く状態を受ける設定になっていません/);
			await world.post('test-control',{});
			await page.read('未受信',()=>page.text().includes('一度も届いていません'));
			assert.match(page.text(),/Actio の仕事出口なし/);
		});

		await t.test('未実行・実行できず・試験FAIL・版の変更・正式検収待ちを、別の言葉で出す',async ()=>{
			await world.send('one','snapshot',world.pulls([pull(1),pull(2,{tests:[{name:'unit',status:'passed',durationMs:10},{name:'e2e',status:'skipped'}]}),
				pull(3,{checkStatus:'action_required',tests:[{name:'unit',status:'failed',durationMs:900}],decision:{state:'needs_human',riskScore:'2',riskThreshold:'15'}}),
				pull(4,{headSha:'b'.repeat(40)}),pull(5,{checkStatus:'running',tests:[]}),pull(6,{tests:[{name:'unit',status:'interrupted'}]}),
				pull(7,{decision:{state:'needs_human',riskScore:'40',riskThreshold:'15'}}),pull(8,{decision:{state:'auto_ok',riskScore:'3',riskThreshold:'15'}}),pull(9,{status:'merged'}),pull(10,{reviewBasis:null})]));
			await page.read('PR',()=>page.card(1));
			for (const [number,label] of [[1,'正式検収待ち'],[2,'未検証'],[3,'試験FAIL'],[4,'版が変わった'],[5,'審査中'],[6,'未検証'],[7,'スコア不足'],[8,'正式検収待ち']])
				assert.ok(mark(page.card(number),label),number+' は '+label+': '+page.card(number).textContent);
			assert.ok(mark(page.card(2),'未実行 ') === undefined && mark(page.card(2),'未実行'));
			assert.ok(mark(page.card(6),'実行できず'));
			assert.match(page.card(4).textContent,/再審査が要る ・ 変わった物: 審査した head/);
			assert.match(page.card(8).textContent,/Revisor は通過 ・ 正式合格ではありません/);
			assert.match(page.card(10).textContent,/審査の版は不明/);
			assert.match(page.text(),/要対応 8審査中 1今は不明 0/);
			// 正式合格・合格という言葉は、否定のほかに出ない
			assert.doesNotMatch(page.text().replaceAll('正式合格ではありません',''),/合格/);
		});

		await t.test('点が低くても試験FAIL のまま。予測と実測は別の行に出す',()=>{
			const rows = page.card(3).querySelectorAll('.pair').map(p=>p.textContent);
			assert.ok(rows.includes('実測（検査）試験FAIL 1') && rows.includes('予測（リスクの見込み）2 / しきい値 15'),rows.join('|'));
		});

		await t.test('絞り込み、折りたたみ、終わった PR を操作でき、読み直しても開いたまま',async ()=>{
			await page.pick('PR','pressing');
			assert.ok(!page.card(5) && page.card(3));
			await page.pick('PR','open');
			page.card(3).querySelector('summary').click();
			assert.equal(page.document.querySelectorAll('summary').find(s=>s.textContent==='終わった PR ・ 1 件').parentNode.open,false);
			await world.send('one','change',world.pulls([pull(3,{checkStatus:'action_required',tests:[{name:'unit',status:'failed',durationMs:950},{name:'later',status:'failed',durationMs:5}]})]));
			await page.read('変わった検査',()=>page.card(3)?.textContent.includes('later'));
			assert.equal(page.card(3).querySelector('details').open,true);
		});

		await t.test('古い観測と欠番の間は、最後に見えた値と断り、今の件数に入れない',async ()=>{
			await world.post('test-control',{ahead:2*minute});
			await page.read('古い',()=>mark(page.card(1),'古い'));
			assert.ok(mark(page.card(1),'前は 正式検収待ち') && !mark(page.card(1),'正式検収待ち'));
			assert.match(page.card(1).textContent,/今は不明です。下は、最後に見えた/);
			assert.match(page.text(),/要対応 0審査中 0今は不明 9/);
			assert.ok(page.card(3).querySelectorAll('.mark').every(m=>!m.classes().includes('bad') && !m.classes().includes('good')));
			await world.post('test-control',{ahead:0});
			await world.send('one','confirmed',null);
			await page.read('最新',()=>mark(page.card(1),'最新'));
			assert.equal((await world.send('one','confirmed',null,{skip:1})).reason,'gap');
			await page.read('同期中',()=>mark(page.card(1),'同期中'));
			await world.send('two','snapshot',world.pulls([pull(1)]));
			await page.read('取り直した',()=>!page.card(2) && mark(page.card(1),'最新'));
		});

		await t.test('子の能力は、Nexus の期限を過ぎたら「使える」と言わない。子で絞れる',async ()=>{
			const at = Date.now();
			const capability = {provider:'claude',model:'m1',version:'2026-12',operations:['run'],efforts:['high'],available:true,reason:null,observedAt:iso(at),expiresAt:iso(at+30_000),settingsVersion:null};
			const state = {version:'v1',route:'wss',settingsHash:'s',assignments:2,keptResults:1,capabilitiesUntil:iso(at+30_000)};
			for (const worker of [office,builder]) await world.send('w-'+worker,'snapshot',[{subject:'worker/'+worker,revision:iso(at),body:state},{subject:'capability/one',revision:iso(at),body:capability}],{worker,source:'worker'});
			await page.read('能力',()=>mark(page.document,'使える'));
			assert.match(page.text(),/2 件 ・ 届けていない結果 1 件/);
			await page.pick('子',builder);
			assert.ok(!page.card(1) && page.text().includes('Revisor の状態は、一度も届いていません'));
			await page.pick('子','all');
			await world.post('test-control',{ahead:40_000});
			await page.read('期限切れ',()=>!mark(page.document,'使える') && mark(page.document,'今は不明'));
			await world.post('test-control',{ahead:0});
		});

		await t.test('判断カードへ進んで答えられ、判定の警告・阻止と収集不明が、実行の結果と別に出る',async ()=>{
			const sheet = JSON.parse(readFileSync(new URL('./fixtures/control/person.json',import.meta.url),'utf8'));
			const saved = await world.post('workflows',sheet);
			const digest = saved.version.digest, flow = saved.workflow.uid;
			await world.post('workflows/'+flow+'/activate',{rev:1,digest});
			const {run} = await world.post('runs',{project:'p1',flow,flowDigest:digest,startKey:'one',title:'公開の前の確かめ',inputs:{target:'demo'}});
			await page.read('判断待ち',()=>page.text().includes('人間の判断待ち ・ 1'));
			assert.match(page.text(),/届いていません。警告が無いとは言えません/);
			const key = {schemaVersion:1,orgId:'ars',environmentId:office,workerId:office,workflowRunId:run.id,nodeId:'check',attempt:1};
			const judged = (sequence,evaluationId,decision,severity) => ({eventId:'e'+sequence,evaluationId,ruleId:'rule-'+sequence,sequence,observedAt:iso(Date.now()),severity,decision,summary:'決まった文',evidenceRef:null});
			await world.post('test-control',{harness:{...key,kind:'events',events:[judged(1,'v1','allow','info'),judged(2,'v2','deny','warning'),judged(3,'v2','deny','error')]}});
			await page.read('判定',()=>mark(page.document,'阻止 1'));
			assert.ok(mark(page.document,'警告 1') && page.text().includes('届いている途中'));
			await page.press('判断カードへ');
			const card = await page.until(()=>page.document.querySelector('[data-run="'+run.id+'"]')?.querySelector('.confirm'),'判断カード');
			await page.press('拒否',card);
			await page.until(()=>page.document.querySelector('[data-run="'+run.id+'"]')?.textContent.includes('取り消した') || !page.document.querySelector('.confirm'),'答えた後');
			await page.press('管制ビュー');
			await page.until(()=>mark(page.document,'収集不明'),'終わったのに最後の番号が来ない');
			assert.match(page.text(),/終わりの知らせが来ていない/);
			assert.match(page.text(),/人間の判断待ち ・ 0/);
			await world.post('test-control',{harness:{...key,kind:'close',lastSequence:3}});
			await page.read('最後まで',()=>page.text().includes('最後まで届いた') && !mark(page.document,'収集不明'));
		});

		await t.test('本人と確かめられない人には、中身を返さない',async ()=>{
			const reply = await fetch(world.base+'/v1/ana/control');
			assert.equal(reply.status,403);
			assert.doesNotMatch(await reply.text(),/Example/);
		});
	} finally {
		await world.stop();
	}
});
