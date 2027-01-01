// Domain: ana-engine. A read-only operator view. The simulation is a separate environment.
const control={env:'cc',worker:'all',service:'all',show:'open',frame:0,services:[],snapshot:null,board:null,closed:'',serial:0,open:new Set()};
const canView=()=>live.verified && live.projects.some(p=>p.operate) && !live.error;
async function boardUpdate() {
	const seq=++control.serial;
	const list=await call('workflows');
	if (!list.viewer.verified || !list.projects.some(p=>p.operate)) throw Error('運営権限が必要です。');
	const projects=list.projects.filter(p=>p.operate).map(p=>p.project);
	const services=(await call('services')).services.filter(s=>s.allowedProjects.some(p=>p==='*'||projects.includes(p)));
	// The copy is optional: this Cc may keep none, and the person may not be allowed to see every environment.
	let board=null,closed='';
	try {board=await call('control');} catch(e) {if (e.code!=='forbidden') throw e;closed=e.message;}
	let snapshot=null;
	if (services.some(s=>s.service==='nodes')) {
		try {
			const reply=await call('test-program-workers'+(control.frame?'/next':''));
			if (reply.synthetic===true) snapshot=reply;
		} catch(e) { if (e.message.includes('403')) throw e; }
	}
	if (seq!==control.serial) return;
	if (control.env==='sandbox' && !snapshot) control.env='cc';
	Object.assign(control,{snapshot,services,board,closed});
}
async function showBoard() {
	try {await refresh();if (!canView()) throw Error('本人確認と運営権限が必要です。');await boardUpdate();navigate('管制ビュー');}
	catch(e) {forgetBoard();failed(e);}
}
function forgetBoard() {Object.assign(control,{snapshot:null,services:[],board:null,closed:''});}
// What a reader can see change. The answer's own time moves on every read and is left out.
const boardSeen = () => [control.services,control.snapshot,control.closed,control.board && {...control.board,at:null}];
const when = at => at ? stamp(Date.parse(at)) : '不明';
const signed = (cls,sign,label) => el('span',{class:'mark '+cls,'data-sign':sign},label);
// A details element that stays open across the redraws of a live view.
function kept(key,label,...kids) {
	const node = fold(label,control.open.has(key),...kids);
	node.ontoggle = () => {node.open ? control.open.add(key) : control.open.delete(key);};
	return node;
}

// Three separate facts: how the state was collected, what each test did, and where the whole review stands.
const collections = {current:['good','✓','最新'],syncing:['hold','…','同期中'],stale:['hold','◷','古い'],conflict:['bad','!','食い違い']};
const verdicts = {merged:['quiet','−','main に入った'],closed:['quiet','−','取り下げ'],reviewing:['act','▶','審査中'],version_changed:['hold','!','版が変わった'],test_failed:['bad','✕','試験FAIL'],
	returned:['bad','✕','差し戻し'],review_stopped:['bad','!','審査が止まった'],unverified:['hold','◇','未検証'],score_over:['hold','!','リスクが高い'],waiting_acceptance:['hold','◇','正式検収待ち']};
const testStates = {passed:['good','✓','成功'],failed:['bad','✕','試験FAIL'],unrun:['quiet','−','未実行'],error:['hold','!','実行できず'],running:['act','▶','実行中'],unknown:['hold','?','結果が分からない']};
const changes = {head:'head',reviewPolicy:'審査の決まり',testDefinition:'検査の定義'};
// The first name people use; the registered one stays beside it.
const shortName = id => id.replace(/^concordia_worker_(?=.)/,'');
const named = id => div('who',el('strong',{},shortName(id)),shortName(id)!==id && tag('soft',id));
const unusable = {usage_limit:'使用量の上限',not_signed_in:'サインインしていない',rejected:'断られた',unavailable:'つながらない'};
// Revisor's risk: the larger, the more dangerous. Above the threshold, or from 100 on, it does not merge by itself.
function forecastText(f) {
	if (f.score===null) return 'まだ出ていない';
	if (f.over===null) return f.score+' ・ しきい値は不明';
	if (!f.over) return f.score+' ・ しきい値 '+f.threshold+' 以内';
	return [f.score,Number(f.score)>Number(f.threshold) && 'しきい値 '+f.threshold+' を超えた',Number(f.score)>=100 && '100 以上は再審査'].filter(Boolean).join(' ・ ');
}
// Whose results these are. A result of another version never reads as one of this version.
const whose = {previous:'前の版で ',unsure:'今の版の物か不明 ・ '};
const over = r => r.verdict==='merged' || r.verdict==='closed';
const pressing = r => ['version_changed','test_failed','returned','review_stopped','unverified','score_over','waiting_acceptance'].includes(r.verdict);
const fresh = row => row.collection==='current';
const collected = row => signed(...(collections[row.collection] || ['hold','?','集まり方が分からない']));
// A value that is not current is the last one seen, never the present one.
const lastSeen = row => fresh(row) ? tag('soft','確かめた時刻 '+when(row.observedAt)) : div('notice','今は不明です。下は、最後に見えた '+when(row.observedAt)+' の値です。');
const verdictMark = row => {
	const [tone,sign,label] = verdicts[row.verdict] || ['hold','?','状態が分からない'];
	return signed(fresh(row)?tone:'quiet',sign,fresh(row)?label:'前は '+label);
};
function reviewCard(r) {
	const count = Object.entries(testStates).filter(([k])=>r.measured[k]>0).map(([k,v])=>v[2]+' '+r.measured[k]);
	const changed = r.changed.map(k=>changes[k]||k).join('、'), from = whose[r.evidence] || '', now = fresh(r) && r.evidence==='current';
	return el('article',{class:'sheet','data-review':r.id},
		div('bar',el('h3',{},r.repository+' #'+r.number),div('inline',verdictMark(r),collected(r))),
		div('',r.title || '題は表示できません'),lastSeen(r),
		r.verdict==='waiting_acceptance' && div('soft',r.revisorPassed?'Revisor は通過 ・ 正式合格ではありません':'検査は成功、リスクはしきい値以内 ・ 人の判断が残っています'),
		r.changed.length>0 && (r.verdict==='reviewing'?div('soft','前の審査から変わった物: '+changed):div('issue','再審査が要る ・ 変わった物: '+changed)),
		!r.basisKnown && !over(r) && div('soft','審査の版は不明'),
		pair('実測（検査）',count.length?from+count.join(' ・ '):'記録なし'),
		pair('予測（リスクの見込み）',(r.forecast.score===null?'':from)+forecastText(r.forecast)),
		kept(r.id,'検査と対象の版',r.evidence==='unsure' && r.tests.length>0 && div('soft','今の版の結果か、前の審査の結果かが分かりません。'),r.tests.map(t=>{
			const [tone,sign,label] = testStates[t.state] || testStates.unknown;
			return div('bar section',el('strong',{},t.name),signed(now?tone:'quiet',sign,(r.evidence==='previous'?whose.previous:'')+label+(t.durationMs===null?'':' ・ '+(t.durationMs/1000).toFixed(1)+' 秒')));
		}),!r.tests.length && div('soft','検査の記録がありません。通ったとは言えません。'),
			r.reviewedHead===r.head?pair('head（審査した物と同じ）',r.head || '不明'):[pair('審査した head',r.reviewedHead || '不明'),pair('今の head',r.head || '不明')],pair('base',r.base || '不明'),pair('指摘',r.reasonCount+' 件 ・ 助言 '+r.advisoryCount+' 件'),div('soft','証跡を開く口は、まだ Revisor にありません。')),
		named(r.workerId));
}
const uncollected = {waiting_for_earlier:'途中の番号が届いていない',lost:'送れなかった記録がある',conflict:'食い違いがある',tail_missing:'最後まで届いていない',not_closed:'終わりの知らせが来ていない'};
// The result of the run, the harness judgements and their collection never stand in for each other.
function harnessLine(run) {
	const rows = control.board?.harness;
	if (!rows) return div('soft','ハーネスの判定 ・ まだ受けていません');
	const mine = rows.filter(h=>h.workflowRunId===run);
	if (!mine.length) return div('soft','ハーネスの判定 ・ 届いていません。警告が無いとは言えません。');
	const sum = k => mine.reduce((n,h)=>n+h.evaluations[k],0);
	const missing = [...new Set(mine.filter(h=>h.collection==='unknown').flatMap(h=>h.reasons))];
	return div('inline','ハーネスの判定',sum('deny')>0 && signed('bad','✕','阻止 '+sum('deny')),sum('warn')+sum('deniedWithWarning')>0 && signed('hold','!','警告 '+(sum('warn')+sum('deniedWithWarning'))),
		tag('soft','許可 '+sum('allow')),missing.length>0 ? [signed('hold','?','収集不明'),tag('soft',missing.map(k=>uncollected[k]||k).join('、'))] : tag('soft',mine.every(h=>h.collection==='complete')?'最後まで届いた':'届いている途中'));
}
function workerCard(w) {
	const live = c => fresh(c) ? (c.available?['good','✓','使える']:['quiet','−','使えない'+(c.reason?' ・ '+(unusable[c.reason] || 'ほかの理由（'+c.reason+'）'):'')]) : ['hold','◷','今は不明'];
	return div('sheet',div('bar',named(w.workerId),collected(w)),lastSeen(w),
		w.state ? [pair('つなぎ方',{wss:'WSS',https:'短い HTTPS',tailnet:'Tailscale'}[w.state.route] || w.state.route),pair('持っている仕事',w.state.assignments+' 件 ・ 届けていない結果 '+w.state.keptResults+' 件')] : div('soft','子の様子は届いていません。'),
		title('Nexus が申告した能力'),w.capabilities.map(c=>div('section',div('bar',el('strong',{},c.provider+' / '+c.model),signed(...live(c))),
			div('soft','版 '+(c.version || '不明')+' ・ Nexus が確かめた時刻 '+when(c.observedAt)+' ・ 期限 '+when(c.expiresAt)))),
		!w.capabilities.length && div('soft','申告がありません。使える能力は不明です。'));
}
function liveBoard() {
	const b = control.board;
	if (control.closed) return div('sheet',signed('quiet','−','閲覧できない'),div('soft',control.closed));
	if (!b?.mirror) return div('sheet',signed('quiet','−','未受信'),div('soft','この Cc は、子から届く状態を受ける設定になっていません。'));
	const mine = r => control.worker==='all' || r.workerId===control.worker;
	const reviews = b.reviews.filter(mine);
	const open = reviews.filter(r=>!over(r)), done = reviews.filter(over);
	const shown = open.filter(r=>control.show==='open' || (control.show==='unknown' ? !fresh(r) : fresh(r) && pressing(r)));
	const from = b.mirror.filter(m=>m.source==='revisor' && mine(m));
	const workers = b.workers.filter(mine);
	return [title('審査（Revisor）'),
		from.length ? [div('inline counts',tag('pill','要対応 '+open.filter(r=>fresh(r) && pressing(r)).length),tag('pill','審査中 '+open.filter(r=>fresh(r) && r.verdict==='reviewing').length),
			tag('pill','今は不明 '+open.filter(r=>!fresh(r)).length),
			from.filter(m=>m.unreadable>0).map(m=>div('issue',shortName(m.workerId)+' ・ 送れなかった PR が '+m.unreadable+' 件あります。')),
			from.filter(m=>m.clockAhead).map(m=>div('issue',shortName(m.workerId)+' ・ PC の時計が管制より進んでいます。')),
			from.filter(m=>m.collection!=='current').map(m=>div('issue',shortName(m.workerId)+' ・ '+(collections[m.collection]?.[2] || '不明')+' ・ 最後に確かめたのは '+when(m.observedAt)))),
			shown.map(reviewCard),!shown.length && div('sheet',from.every(m=>m.collection==='current')?'当てはまる PR はありません。':'当てはまる PR は見えていません。今の件数は不明です。'),
			done.length>0 && kept('done','終わった PR ・ '+done.length+' 件',done.map(reviewCard))]
			: div('sheet',signed('quiet','−','未受信'),div('soft','Revisor の状態は、一度も届いていません。')),
		title('子と能力'),workers.map(workerCard),!workers.length && div('sheet',signed('quiet','−','未受信'),div('soft','子の様子は、一度も届いていません。')),
		title('まだ届かない状態'),div('sheet',pair('Actio の仕事',signed('quiet','−','出口なし')),pair('Excubitor のサービス',signed('quiet','−','出口なし')),div('soft','知らせる口がまだ無いので、動いているとも止まっているとも言えません。'))];
}
function observation(s,now,ttl) {
	if (!s || !Number.isFinite(s.observedAt) || s.observedAt>now) return '未観測';
	if (now-s.observedAt>ttl) return '期限切れ';
	return s.online===false?'停止':s.online===true?(s.query && s.conversation?'稼働':'異常'):'未観測';
}
function workPanel(e,now,ttl) {
	const x=e.payload;
	const names={running:'実行中',failed:'試験FAIL',passed:'成功',unrun:'未実行'};
	const old=now-e.observedAt>ttl;
	const content=e.type==='actio.task' ? [
		div('bar',el('h3',{},'Actio ・ '+x.task),tag('mark '+(x.state==='decision'?'hold':'act'),({decision:'本人の判断待ち',delegated:'委託済み',held:'保留'})[x.state])),
		pair('進捗',x.progress+'% ・ '+(x.runnable?'実行候補':'実行不可')+(x.stalled?' ・ 滞留':'')),
		x.state==='decision'?div('confirm','本人が対象・範囲・影響を確認するまで開始しません。'):null,
		pair('照合先',x.ref)
	] : [
		div('bar',el('h3',{},'Revisor ・ '+x.review),tag('soft','予測（リスクの見込み） '+x.score+' / '+x.scale+' ・ '+x.method)),
		pair('固定 SHA',x.head),div('soft','個別検査の結果です。正式な審査は未接続です。'),
		x.tests.map(t=>div('section',div('bar',el('strong',{},t.name),tag('mark '+({failed:'bad',passed:'good',running:'act',unrun:'quiet'})[t.state],names[t.state]+' ・ '+t.progress+'%')),
			t.reason && div('issue','理由 ・ '+t.reason),
			t.evidence!=='pending' && btn('証跡 '+t.evidence,()=>show('合成証跡',pair('対象',x.head),pre(t),btn('閉じる',close)),'ghost','eye')))
	];
	return div('sheet',e.gap && div('notice','同期中 ・ 途中の知らせが欠けています。下は欠ける前の値です。'),!e.gap && old && div('notice','古い ・ 今は不明です。下は最後に見えた値です。'),content,div('times',e.workerId+' ・ '+e.runId+' ・ seq '+e.sequence+' ・ 模擬時刻 '+e.observedAt+' 秒'));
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
	const filter=(name,items,k)=>el('label',{},name,select(name,items,control[k],v=>{control[k]=v;if (k==='env') control.worker='all';draw();}));
	return div('wrap narrow',div('bar',el('h1',{},'管制ビュー'),btn('再読込',showBoard)),
		div('views',d && filter('環境',[['cc','この Cc'],['sandbox','隔離試験（合成）']],'env'),
			!sandbox && control.board?.mirror && filter('子',[['all','すべて'],...[...new Set(control.board.mirror.map(m=>m.workerId))].map(k=>[k,shortName(k)])],'worker'),
			!sandbox && control.board?.mirror && filter('PR',[['open','開いている物すべて'],['pressing','要対応だけ'],['unknown','今は不明だけ']],'show'),
			sandbox && filter('ワーカー',[['all','すべて'],...Object.keys(d.children).map(k=>[k,k])],'worker'),
			sandbox && filter('仕事',[['all','すべて'],['actio.task','Actio'],['revisor.review','Revisor']],'service')),
		sandbox ? [
			div('soft intro','合成イベント ・ 実サービス未接続 ・ 観測時刻は試験時計'),
			div('bar',title('仕事の進捗'),!control.frame && btn('次の合成イベント',()=>{control.frame=1;showBoard();},'main','play')),
			d.progress.filter(e=>visible(e.workerId) && (control.service==='all'||e.type===control.service)).map(e=>workPanel(e,d.now,d.maxAge)),
			div('bar',title('子と Nexus'),btn('子の設定',workerDirectory)),
			Object.entries(d.children).filter(([k])=>visible(k)).map(([id,w])=>div('sheet',
				div('bar',el('strong',{},id),tag('soft','Nexus ・ '+observation(w.snapshot,d.now,d.maxAge))),
				pair('要求',w.enabled?'既定 '+d.profiles[w.default].model:'使用オフ'),
				pair('登録先',w.endpoint),pair('観測時刻',w.snapshot.observedAt+' 秒'),
				pair('観測した能力',w.snapshot.capability),pair('利用可能',Object.values(w.snapshot.observed).map(m=>m.provider+' / '+m.model+' ・ '+m.version).join('、'))))
		] : [
			div('soft intro','この Cc の台帳と、子から届いた状態 ・ 5 秒ごとに読み直します'),
			gates.length>0 && [title('実装の必須検査'),gates.map(requiredGate)],
		title('人間の判断待ち ・ '+waiting.length),waiting.map(x=>div('sheet',el('strong',{},x.command),div('',x.reason),btn('判断カードへ',()=>openRun(x.run)))),
			liveBoard(),
			title('ワークフロー'),rows.map(r=>div('sheet',div('bar',el('strong',{},r.title),replaced.has(r.id)?tag('soft','旧版 ・ 新しい検査に移行'):runMark(r)),div('',r.stateText),div('soft',r.why||r.message||''),harnessLine(r.id),btn('工程へ',()=>openRun(r.id)))),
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
	const names={running:'実行中',failed:'試験FAIL',passed:'成功',unrun:'未実行'};
	const observed=row.report.result;
	const text=row.testStatus==='passed' ? (receipt?'試験 PASS':'台帳の照合待ち') :
		({unrun:'未実行・証跡不足',running:'試験中',failed:'試験FAIL',invalid:'照合不一致'})[row.testStatus]||'未確認';
	return el('article',{class:'sheet','data-gate':row.run},
		div('bar',el('h3',{},row.repo+' / '+row.candidate),tag('mark '+(row.testStatus==='failed'?'bad':receipt && row.testStatus==='passed'?'good':'hold'),text)),
		div('soft','合成検査 ・ 正式検収なし ・ マージ不可'),
		pair('レビュー',observed.review),pair('予測（リスクの見込み）',observed.score+' （'+observed.scale+'） ・ '+observed.method),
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
