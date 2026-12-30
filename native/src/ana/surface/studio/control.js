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
	const waiting=live.decisions.filter(x=>rows.some(r=>r.id===x.run));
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
			title('人間の判断待ち ・ '+waiting.length),waiting.map(x=>div('sheet',el('strong',{},x.command),div('',x.reason),btn('判断カードへ',()=>openRun(x.run)))),
			title('ワークフロー'),rows.map(r=>div('sheet',div('bar',el('strong',{},r.title),runMark(r)),div('',r.stateText),div('soft',r.why||r.message||''),btn('工程へ',()=>openRun(r.id)))),
			!rows.length && div('sheet','対象の実行はありません。'),
			title('サービスの登録'),div('soft','カタログの登録と稼働状態は別です。'),
			control.services.map(s=>div('sheet',div('bar',el('strong',{},s.service),tag('soft','稼働 ・ 未観測')),
				pair('登録',s.ready?'宣言 v'+s.revision:'未確認'),pair('接続先・観測時刻','未接続'),
				fold('許可された機能',false,(s.actions||[]).filter(a=>a.allowed).map(a=>pair(a.subject,a.version)))))
		]);
}
