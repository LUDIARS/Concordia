// 管制ビューの見た目を人が確かめるための 1 画面。古い値・欠番・未実行・試験FAIL・正式検収待ち・予測と実測を、1 度に出したままにする。
// 使い方: node native/tests/ana/control_view_demo.mjs <concordia_ana_studio_test_host>   (Ctrl+C で終わる)
// 中身は全部、作った物。子・Revisor・Nexus・ワークフローの提供者は動いていない。合否の確かめは control_view.mjs が行う。
import {builder,iso,judged,minute,office,pull,startHost} from './control_view_host.mjs';

const lab = 'concordia_worker_lab';
const world = await startHost(process.argv[2]);
const passed = {name:'unit',status:'passed',durationMs:1200};
const decision = (riskScore,state='needs_human') => ({decision:{state,riskScore,riskThreshold:'15'}});
const long = '通知の送り直しで、同じ相手に二度届かないようにし、失敗した分だけを後から確かめられるようにする (長い題が折り返すかを見るための物)';
const worker = (name,at,change={}) => ({subject:'worker/'+name,revision:iso(at),body:{version:'v1',route:'wss',settingsHash:'s',assignments:2,keptResults:0,capabilitiesUntil:iso(at+60*minute),...change}});
const capability = (id,at,change={}) => ({subject:'capability/'+id,revision:iso(at),body:{provider:'claude',model:'model-'+id,version:'2026-12',operations:['run'],efforts:['high'],available:true,reason:null,
	observedAt:iso(at),expiresAt:iso(at+60*minute),settingsVersion:null,...change}});

const now = Date.now();
// 本社: 届き続けている
await world.send('office','snapshot',world.pulls([
	pull(101,{title:long,...decision('12')}),
	pull(102,{title:'検査が落ちた。予測の点は低い',checkStatus:'action_required',tests:[passed,{name:'結合テスト',status:'failed',durationMs:92_000},{name:'lint',status:'passed',durationMs:800}],...decision('2')}),
	pull(103,{title:'動いていない検査がある',tests:[passed,{name:'e2e',status:'skipped'},{name:'Windows',status:'interrupted'}],...decision('4')}),
	pull(104,{title:'審査の後に head が進んだ',headSha:'b'.repeat(40)}),
	pull(105,{title:'審査し直している途中。前の結果が残っている',checkStatus:'running'}),
	pull(106,{title:'検査は通ったが、予測の点がしきい値より高い',...decision('40')}),
	pull(107,{title:'Revisor は通過。検収はまだ',...decision('3','auto_ok')}),
	pull(108,{title:'マージ済み',status:'merged',...decision('3','merged')})]));
await world.send('office-self','snapshot',[worker(office,now,{keptResults:1}),capability('a',now),capability('b',now,{available:false,reason:'usage_limit'})],{source:'worker'});
// 開発機: 10 分前から届いていない
await world.send('builder','snapshot',world.pulls([pull(201,{repository:'Example/Tool',title:'最後に見えた時は検収待ち'}),
	pull(202,{repository:'Example/Tool',title:'最後に見えた時は試験FAIL',checkStatus:'action_required',tests:[{name:'unit',status:'failed',durationMs:900}]})]),{worker:builder,at:now-10*minute});
await world.send('builder-self','snapshot',[worker(builder,now-10*minute),capability('c',now-10*minute)],{worker:builder,source:'worker',at:now-10*minute});
// 実験機: 途中の番号が抜けて、取り直しを待っている
await world.send('lab','snapshot',world.pulls([pull(301,{repository:'Example/Lab',title:'番号が抜ける前に見えた物'})]),{worker:lab});
await world.send('lab','confirmed',null,{worker:lab,skip:1});
// 人の判断を待つ実行。判定の記録は、2 番が届いていない
const run = await world.startRun('公開の前の確かめ');
for (const events of [[judged(1,'v1','allow','info')],[judged(3,'v2','deny','warning'),judged(4,'v2','deny','error')]])
	await world.post('test-control',{harness:{schemaVersion:1,orgId:'ars',environmentId:office,workerId:office,workflowRunId:run.id,nodeId:'check',attempt:1,kind:'events',events}});

// 本社だけは、見ている間も最新のままにする
const fresh = setInterval(()=>Promise.all([world.send('office','confirmed',null),world.send('office-self','confirmed',null,{source:'worker'})]).catch(error=>{console.error(error.message); process.exitCode = 1; end();}),20_000);
const end = ()=>{clearInterval(fresh); world.stop().then(()=>process.exit());};
process.on('SIGINT',end).on('SIGTERM',end);
console.log(world.base+'/ana/workflows');
console.log('「本人の確認」→ 管理トークンに test-token →「確認する」→「管制ビュー」');
