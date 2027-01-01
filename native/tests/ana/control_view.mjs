// 管制ビューの画面: 本物の口・写し・判定の台帳と、画面の本物のスクリプトを通す。子・Revisor・時計は試験の物。ブラウザーは使わないので、見た目 (幅・折り返し) は確かめない。
// 使い方: node native/tests/ana/control_view.mjs <concordia_ana_studio_test_host>
import assert from 'node:assert/strict';
import {mkdtemp,rm,writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {test} from 'node:test';
import {pathToFileURL} from 'node:url';
import {builder,iso,judged,minute,office,pull,startHost} from './control_view_host.mjs';
import {openPage} from './tiny_dom.mjs';

async function openView(base) {
	const html = await (await fetch(base+'/ana/workflows')).text();
	const page = openPage(base);
	const script = html.slice(html.indexOf('>',html.lastIndexOf('<script'))+1,html.lastIndexOf('</script>'));
	//配られた画面のスクリプトを、そのまま 1 つのファイルにして読み込む。画面の部品 (document など) は引数で渡す
	const folder = await mkdtemp(join(tmpdir(),'control-view-'));
	try {
		const file = join(folder,'page.mjs');
		await writeFile(file,'export default function ('+Object.keys(page.globals).join(',')+') {\n'+script+'\n}\n');
		(await import(pathToFileURL(file).href)).default(...Object.values(page.globals));
	} finally {
		await rm(folder,{recursive:true});
	}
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
}
const mark = (node,label) => node.querySelectorAll('.mark').find(m=>m.textContent===label);

test('管制ビュー',{timeout:120_000},async t=>{
	const world = await startHost(process.argv[2]);
	try {
		const page = await openView(world.base);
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
			for (const [number,label] of [[1,'正式検収待ち'],[2,'未検証'],[3,'試験FAIL'],[4,'版が変わった'],[5,'審査中'],[6,'未検証'],[7,'リスクが高い'],[8,'正式検収待ち']])
				assert.ok(mark(page.card(number),label),number+' は '+label+': '+page.card(number).textContent);
			assert.ok(mark(page.card(2),'未実行 ') === undefined && mark(page.card(2),'未実行'));
			assert.ok(mark(page.card(6),'実行できず'));
			assert.match(page.card(4).textContent,/再審査が要る ・ 変わった物: head/);
			assert.match(page.card(8).textContent,/Revisor は通過 ・ 正式合格ではありません/);
			assert.match(page.card(10).textContent,/審査の版は不明/);
			assert.match(page.text(),/要対応 8審査中 1今は不明 0/);
			// 正式合格・合格という言葉は、否定のほかに出ない
			assert.doesNotMatch(page.text().replaceAll('正式合格ではありません',''),/合格/);
		});

		await t.test('前の版の結果は、今の結果に見えない。リスクは大きいほど危ないと読める',()=>{
			const rows = number => page.card(number).querySelectorAll('.pair').map(p=>p.textContent);
			assert.ok(rows(4).includes('実測（検査）前の版で 成功 1') && rows(4).includes('予測（リスクの見込み）前の版で 12 ・ しきい値 15 以内'),rows(4).join('|'));
			assert.ok(rows(4).includes('審査した head'+'a'.repeat(40)) && rows(4).includes('今の head'+'b'.repeat(40)),rows(4).join('|'));
			assert.ok(mark(page.card(4),'前の版で 成功 ・ 1.2 秒').classes().includes('quiet') && !page.card(4).querySelectorAll('details .mark').some(m=>m.classes().includes('good')));
			assert.ok(rows(7).includes('予測（リスクの見込み）40 ・ しきい値 15 を超えた'),rows(7).join('|'));
			assert.ok(rows(5).includes('予測（リスクの見込み）今の版の物か不明 ・ 12 ・ しきい値 15 以内'),rows(5).join('|'));
			assert.doesNotMatch(page.text(),/スコア不足/);
		});

		await t.test('急ぐ物から並び、今いる見出しが選ばれ、子は短い名前が先に出る',()=>{
			assert.deepEqual(page.document.querySelectorAll('[data-review]').map(c=>c.getAttribute('data-review').slice(9)),['3','4','7','2','6','1','8','10','5','9']);
			const tabs = page.document.querySelectorAll('nav button');
			assert.deepEqual(tabs.map(b=>b.textContent),['エディター','定義一覧','実行一覧','管制ビュー']);
			assert.deepEqual(tabs.filter(b=>b.getAttribute('aria-current')==='page').map(b=>b.textContent),['管制ビュー']);
			assert.equal(page.card(1).querySelector('.who').textContent,'office'+office);
		});

		await t.test('点が低くても試験FAIL のまま。予測と実測は別の行に出す',()=>{
			const rows = page.card(3).querySelectorAll('.pair').map(p=>p.textContent);
			assert.ok(rows.includes('実測（検査）試験FAIL 1') && rows.includes('予測（リスクの見込み）2 ・ しきい値 15 以内'),rows.join('|'));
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
			const run = await world.startRun('公開の前の確かめ');
			await page.read('判断待ち',()=>page.text().includes('人間の判断待ち ・ 1'));
			assert.match(page.text(),/届いていません。警告が無いとは言えません/);
			const key = {schemaVersion:1,orgId:'ars',environmentId:office,workerId:office,workflowRunId:run.id,nodeId:'check',attempt:1};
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
