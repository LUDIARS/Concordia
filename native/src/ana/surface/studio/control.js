// Domain: ana-engine. A read-only operator view. The simulation is a separate environment.
const control={env:'cc',worker:'all',service:'all',frame:0,services:[],snapshot:null,serial:0};
const canView=()=>live.verified && live.projects.some(p=>p.operate) && !live.error;
async function boardUpdate() {
	const seq=++control.serial;
	const list=await call('workflows');
	if (!list.viewer.verified || !list.projects.some(p=>p.operate)) throw Error('運営権限が必要です。');
	const projects=list.projects.filter(p=>p.operate).map(p=>p.project);
	const services=(await call('services')).services.filter(s=>s.allowedProjects.some(p=>p==='*'||projects.includes(p)));
	let snapshot=null;
	if (services.some(s=>s.service==='nodes')) {
		try {
			const reply=await call('test-program-workers'+(control.frame?'/next':''));
			if (reply.synthetic===true) snapshot=reply;
		} catch(e) { if (e.message.includes('403')) throw e; }
	}
	if (seq!==control.serial) return;
	if (control.env==='sandbox' && !snapshot) control.env='cc';
	Object.assign(control,{snapshot,services});
}
async function showBoard() {
	try {await refresh();if (!canView()) throw Error('本人確認と運営権限が必要です。');await boardUpdate();navigate('管制ビュー');}
	catch(e) {control.snapshot=null;control.services=[];failed(e);}
}
function observation(s,now,ttl) {
	if (!s || !Number.isFinite(s.observedAt) || s.observedAt>now) return '未観測';
	if (now-s.observedAt>ttl) return '期限切れ';
	return s.online===false?'停止':s.online===true?(s.query && s.conversation?'稼働':'異常'):'未観測';
}
function workPanel(e) {
	const x=e.payload;
	const names={running:'実行中',failed:'失敗',passed:'合格',unrun:'未実行'};
	const content=e.type==='actio.task' ? [
		div('bar',el('h3',{},'Actio ・ '+x.task),tag('mark '+(x.state==='decision'?'hold':'act'),({decision:'本人の判断待ち',delegated:'委託済み',held:'保留'})[x.state])),
		pair('進捗',x.progress+'% ・ '+(x.runnable?'実行候補':'実行不可')+(x.stalled?' ・ 滞留':'')),
		x.state==='decision'?div('confirm','本人が対象・範囲・影響を確認するまで開始しません。'):null,
		pair('照合先',x.ref)
	] : [
		div('bar',el('h3',{},'Revisor ・ '+x.review),tag('soft','予測 '+x.score+' / '+x.scale+' ・ '+x.method)),
		pair('固定 SHA',x.head),div('soft','個別検査の結果です。正式な審査は未接続です。'),
		x.tests.map(t=>div('section',div('bar',el('strong',{},t.name),tag('mark '+({failed:'bad',passed:'good',running:'act',unrun:'quiet'})[t.state],names[t.state]+' ・ '+t.progress+'%')),
			t.reason && div('issue','理由 ・ '+t.reason),
			t.evidence!=='pending' && btn('証跡 '+t.evidence,()=>show('合成証跡',pair('対象',x.head),pre(t),btn('閉じる',close)),'ghost','eye')))
	];
	return div('sheet',content,div('times',e.workerId+' ・ '+e.runId+' ・ seq '+e.sequence+' ・ 模擬時刻 '+e.observedAt+' 秒'));
}
function controlBoard() {
	if (!canView()) return div('wrap narrow','運営権限を確認できません。');
	const d=control.snapshot;
	const sandbox=control.env==='sandbox' && d;
	const visible=id=>control.worker==='all'||control.worker===id;
	const rows=live.runs.filter(r=>operates(r.project));
	const gates=(d?.gates||[]).filter(r=>r.synthetic===true && operates(r.project));
	const replaced=new Set(gates.flatMap(g=>g.replaced));
	const waiting=live.decisions.filter(x=>!replaced.has(x.run) && rows.some(r=>r.id===x.run));
	const filter=(name,items,k)=>el('label',{},name,select(name,items,control[k],v=>{control[k]=v;draw();}));
	return div('wrap narrow',div('bar',el('h1',{},'管制ビュー'),btn('再読込',showBoard)),
		div('inline',filter('環境',[['cc','この Cc'],...(d?[['sandbox','隔離試験（合成）']]:[])],'env'),
			sandbox && filter('ワーカー',[['all','すべて'],...Object.keys(d.children).map(k=>[k,k])],'worker'),
			sandbox && filter('仕事',[['all','すべて'],['actio.task','Actio'],['revisor.review','Revisor']],'service')),
		sandbox ? [
			div('soft intro','合成イベント ・ 実サービス未接続 ・ 観測時刻は試験時計'),
			div('bar',title('仕事の進捗'),!control.frame && btn('次の合成イベント',()=>{control.frame=1;showBoard();},'main','play')),
			d.progress.filter(e=>visible(e.workerId) && (control.service==='all'||e.type===control.service)).map(workPanel),
			div('bar',title('子と Nexus'),btn('子の設定',workerDirectory)),
			Object.entries(d.children).filter(([k])=>visible(k)).map(([id,w])=>div('sheet',
				div('bar',el('strong',{},id),tag('soft','Nexus ・ '+observation(w.snapshot,d.now,d.maxAge))),
				pair('要求',w.enabled?'既定 '+d.profiles[w.default].model:'使用オフ'),
				pair('登録先',w.endpoint),pair('観測時刻',w.snapshot.observedAt+' 秒'),
				pair('観測した能力',w.snapshot.capability),pair('利用可能',Object.values(w.snapshot.observed).map(m=>m.provider+' / '+m.model+' ・ '+m.version).join('、'))))
		] : [
			div('soft intro','この親の台帳 ・ 直近100件から表示 ・ 外部の進捗は未接続'),
			gates.length>0 && [title('実装の必須検査'),gates.map(requiredGate)],
		title('人間の判断待ち ・ '+waiting.length),waiting.map(x=>div('sheet',el('strong',{},x.command),div('',x.reason),btn('判断カードへ',()=>openRun(x.run)))),
			title('ワークフロー'),rows.map(r=>div('sheet',div('bar',el('strong',{},r.title),replaced.has(r.id)?tag('soft','旧版 ・ 新しい検査に移行'):runMark(r)),div('',r.stateText),div('soft',r.why||r.message||''),btn('工程へ',()=>openRun(r.id)))),
			!rows.length && div('sheet','対象の実行はありません。'),
			title('サービスの登録'),div('soft','カタログの登録と稼働状態は別です。'),
			control.services.map(s=>div('sheet',div('bar',el('strong',{},s.service),tag('soft','稼働 ・ 未観測')),
				pair('登録',s.ready?'宣言 v'+s.revision:'未確認'),pair('接続先・観測時刻','未接続'),
				fold('許可された機能',false,(s.actions||[]).filter(a=>a.allowed).map(a=>pair(a.subject,a.version)))))
		]);
}

// Service observations, workflow receipt and publication authority are independent.
function requiredGate(row) {
	const run=live.runs.find(r=>r.id===row.run && r.project===row.project);
	const receipt=run && ((run.status==='waiting_person' && run.state===row.receiptStep) || run.status==='completed');
	const names={running:'実行中',failed:'失敗',passed:'合格',unrun:'未実行'};
	const observed=row.report.result;
	const text=row.testStatus==='passed' ? (receipt?'試験 PASS':'台帳の照合待ち') :
		({unrun:'未実行・証跡不足',running:'試験中',failed:'試験失敗',invalid:'照合不一致'})[row.testStatus]||'未確認';
	return el('article',{class:'sheet','data-gate':row.run},
		div('bar',el('h3',{},row.repo+' / '+row.candidate),tag('mark '+(row.testStatus==='failed'?'bad':receipt && row.testStatus==='passed'?'good':'hold'),text)),
		div('soft','合成検査 ・ 正式検収なし ・ マージ不可'),
		pair('レビュー',observed.review),pair('予測',observed.score+' （'+observed.scale+'） ・ '+observed.method),
		row.changed.length>0 && pair('再審査',row.changed.join('、')+' 変更'),
		pair('head',row.head),pair('base',row.base),
		fold('実装 manifest と受付',false,pair('SHA-256',row.manifest),pair('通知',row.lastEvent),pair('実行 ID',row.run)),
		observed.tests.map(t=>{
			const check=row.checks.find(c=>c.id===t.name);
			const proof=row.report.proofs[t.evidence];
			return div('section',div('bar',el('strong',{},t.name),tag('mark '+(t.state==='failed'?'bad':t.state==='passed'&&proof?'good':'quiet'),names[t.state]+' ・ '+t.progress+'%')),
				div('soft',(check.kind==='worker'?'委託先':'サービス')+' ・ '+check.target+' ・ '+check.capability),
				t.reason && div('issue','理由 ・ '+t.reason),
				proof ? btn('証跡を開く '+t.name,()=>show('合成検査の証跡',pair('参照',t.evidence),pair('内容 SHA-256',proof.digest),pair('固定 head',row.head),btn('閉じる',close)),'ghost','eye') : div('soft','証跡未着'));
		}),
		div('bar section',div('soft',run?run.statusText+' ・ '+run.stateText:'台帳の照合待ち'),run && btn('レビュー工程へ',()=>openRun(run.id))));
}
