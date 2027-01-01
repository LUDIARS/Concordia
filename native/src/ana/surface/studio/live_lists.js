// Saved versions, explicit starts and the runs of this Cc.
async function openWork(next) {
	const go = async ()=>{
		close();
		try {
			await partsOf(next.project);
			work = next;
			picked = work.steps[0]?.id || 'start';
			unfolded = !narrow.matches;
			live.problems = [];
			live.notices = [];
			navigate('エディター');
			recheck();
		} catch (error) { failed(error); }
	};
	if (work?.dirty) return show('保存していない編集があります',pathOf(work)+' の編集を捨てて開きますか。',div('actions',btn('キャンセル',close),btn('捨てて開く',go,'danger')));
	return go();
}
function createWork() {
	const mine = live.projects.filter(p=>p.edit);
	if (!mine.length) return live.verified ? show('作れません','このワークフローを編集する役割（workflow-editor）がありません。') : askToken();
	let project = mine[0].project;
	show('新規作成',mine.length>1 && el('label',{},'プロジェクト',select('プロジェクト',mine.map(p=>[p.project,p.project]),project,v=>{project=v;})),mine.length===1 && pair('プロジェクト',project),
		div('soft','人が確かめる 1 ステップから始めます。'),div('actions',btn('キャンセル',close),btn('作る',async ()=>{
			try {
				const parts = await partsOf(project);
				openWork(emptyWork(project,parts.roles.find(r=>r!=='operator') || parts.roles[0] || 'operator'));
			} catch (error) { failed(error); }
		},'main','add')));
}
function renameWork() {
	const group = input('グループ名',work.group,48,()=>{});
	const name = input('ワークフロー名',work.title,48,()=>{});
	const issue = div('issue');
	show('名前を変更',el('label',{},'グループ名',group),el('label',{},'ワークフロー名',name),div('soft','グループは分類のみ。保存した版と過去の実行には、元の名前が残ります。'),issue,div('actions',btn('変更',()=>{
		if (!validName(group.value) || !validName(name.value)) {issue.textContent='各48文字以内で入力してください。「/」は使えません。'; return;}
		Object.assign(work,{group:group.value.trim(),title:name.value.trim()});
		close();
		changed();
	},'main')));
}
const stepLines = flow => el('ol',{},flow.states.filter(s=>!s.end).map(s=>el('li',{},s.summary,'　',tag('soft',s.ask===agentAsk ? (s.with.agent?.const || '外のエージェント')+' に頼む' : s.ask || s.decision.role+' が答える'))));
function saveWork() {
	if (!mayEdit(work.project)) return askToken();
	const body = bodyOf(work);
	const clean = !live.problems.length;
	const publishes = live.projects.some(p=>p.project===work.project && p.publish);
	const send = async activates=>{
		try {
			const saved = await call('workflows',body);
			Object.assign(work,{uid:saved.workflow.uid,baseRev:saved.version.rev,dirty:false});
			if (activates) await call('workflows/'+enc(work.uid)+'/activate',{rev:saved.version.rev,digest:saved.version.digest});
			await refresh();
			close();
			navigate('ワークフロー一覧');
		} catch (error) { await refresh(); draw(); failed(error); }
	};
	show('新しい版を保存',div('bar',el('strong',{},pathOf(work)),tag('pill','v'+(work.baseRev+1)+' ・ '+work.project)),stepLines(body.definition),
		[...live.problems,...live.notices].map(p=>div('issue',where(p),p.message)),div('soft',clean?'「動かせるようにする」を選ぶと、次に始める 1 件からこの版を使います。進行中の実行は前の版のまま続きます。':'直す所があるので、保存だけできます。',!publishes && ' 動かす版を決めるのは、workflow-publisher の役割の人です。'),
		div('actions',btn('キャンセル',close),btn('保存だけ',()=>send(false),'','save'),btn('保存して動かせるようにする',()=>send(true),'main','check',{disabled:!clean || !publishes})));
}
async function versionsOf(entry) {
	try {
		const {versions} = await call('workflows/'+enc(entry.uid));
		show(pathOf(entry)+' の版',versions.map(v=>div('sheet',div('bar',el('strong',{},'v'+v.rev+' ・ '+v.group+'/'+v.title),v.rev===entry.active && tag('valid',icon('check'),'動かせる版')),
			div('soft',stamp(Date.parse(v.at))),stepLines(v.flow),div('actions',btn('この版を元に編集',()=>openWork(workOf(entry,v)),'','eye'),
				entry.canPublish && v.rev!==entry.active && btn('この版を動かせるようにする',()=>change(entry,'activate',{rev:v.rev,digest:v.digest}),'main','check')))));
	} catch (error) { failed(error); }
}
async function change(entry,what,body) {
	try {
		await call('workflows/'+enc(entry.uid)+'/'+what,body);
		close();
		await refresh();
		draw();
	} catch (error) { failed(error); }
}
async function editLatest(entry) {
	try { const {versions} = await call('workflows/'+enc(entry.uid)); openWork(workOf(entry,versions[0])); } catch (error) { failed(error); }
}
async function startWork(entry) {
	if (!entry.canStart) return live.verified ? show('始められません','このプロジェクトの operator の役割が要ります。') : askToken();
	try {
		const {versions} = await call('workflows/'+enc(entry.uid));
		const version = versions.find(v=>v.rev===entry.active);
		const values = {};
		const startKey = crypto.randomUUID();	// one dialog is one start, however often it is sent
		const fields = Object.entries(version.flow.inputs).map(([name,f])=>{
			const label = name+' ／ '+(typeNames[f.type]||f.type);
			if (name.startsWith('private-') && f.type==='id') return privateField(name+' ／ 自由記述',v=>{values[name]=v;});
			if (f.type==='bool') values[name]=false;
			const box = f.type==='bool' ? select(label,[['false','いいえ'],['true','はい']],'false',v=>{values[name]=v==='true';}) :
				f.type==='enum' ? select(label,[['','選ぶ'],...f.values.map(v=>[v,v])],'',v=>{values[name]=v;}) :
				input(label,'',128,v=>{values[name]=['positive','uint'].includes(f.type)?Number(v):v.trim();});
			return el('label',{},label,box);
		});
		let name = '', entity = '';
		const issue = div('issue');
		const go = btn('1件を始める',async ()=>{
			go.disabled = true;
			try {
				const inputs = Object.fromEntries(Object.entries(values).filter(([,v])=>v!=='' && !Number.isNaN(v)));
				const body = {project:entry.project,flow:entry.uid,flowDigest:version.digest,startKey,inputs,title:name.trim() || pathOf(entry)};
				if (version.flow.start.once) body.entity = entity.trim();
				const {run} = await call('runs',body);
				close();
				openRun(run.id);
			} catch (error) { go.disabled=false; if (error.code==='identity_required') failed(error); else issue.textContent = error.message; }
		},'main','play');
		show('実行を始める',div('bar',el('strong',{},pathOf(entry)),tag('pill','v'+version.rev+' ・ '+entry.project)),stepLines(version.flow),fields,
			version.flow.start.once && el('label',{},'対象（同時に 1 件だけ）',input('対象','',96,v=>{entity=v;})),
			el('label',{},'この実行の名前',input('この実行の名前','',80,v=>{name=v;})),div('notice','本物の運営エンジンで動きます。人の判断が要る所で止まり、答えを待ちます。'),issue,div('actions',btn('キャンセル',close),go));
	} catch (error) { failed(error); }
}
function entryCard(entry) {
	const state = !entry.active ? tag('soft','動かせる版なし') : entry.startable ? entry.notices.length ? tag('issue','登録に無い仕事がある ・ v'+entry.active) : tag('valid',icon('check'),'動かせる ・ v'+entry.active) : tag('issue','いまは動かせない ・ v'+entry.active);
	return div('sheet entry',div('bar',div('',el('strong',{},pathOf(entry)),div('soft',entry.project+' ・ 最新 v'+entry.latest+' ・ '+stamp(Date.parse(entry.updatedAt)))),state),
		outline(entry.steps),[...entry.problems || [],...entry.notices || []].map(p=>div('issue',p.message)),lastRun(live.runs.filter(r=>r.flow===entry.uid)),
		entry.nextAt && div('soft','次は '+stamp(Date.parse(entry.nextAt))+' に始まる'),entry.scheduleNote && div('issue',entry.scheduleNote),
		div('actions',entry.active>0 && entry.canPublish && btn('止める',()=>show('新しい実行を止める',pathOf(entry)+' の新しい実行を受けなくします。進行中の実行は続きます。',div('actions',btn('キャンセル',close),btn('止める',()=>change(entry,'stop',{}),'danger'))),'ghost'),
			btn('版',()=>versionsOf(entry),'','list'),btn('編集',()=>editLatest(entry),'','eye'),btn('始める',()=>startWork(entry),'main','play',{disabled:!entry.startable})));
}
// Who does each step: a person, an outside agent, or a connected service.
function outline(steps=[]) {
	return el('ol',{class:'outline'},steps.map((s,i)=>{
		const [pic,cls,who] = s.agent ? ['spark','ai',s.agent] : s.asks ? [s.role?'person':'receipt',s.role?'owner':'standard',s.role?s.role+' が許した後に頼む':s.asks] : ['person','owner',s.role+' が決める'];
		return el('li',{},tag('number',numbered(i)),tag(cls,icon(pic)),tag('grow',s.text),tag('soft',who));
	}));
}
function lastRun(runs,own=true) {
	const last = runs[0];
	if (!last) return div('soft latest',live.allRuns.length<100 ? 'まだ動かしていません。' : '最近の 100 件の実行の中にはありません。');
	const open = live.decisions.filter(d=>runs.some(r=>r.id===d.run));
	return div('latest bar',div('inline',tag('soft','前回'),runMark(last),tag('',last.title),tag('soft',stamp(Date.parse(last.updatedAt)))),
		div('inline',open.length>0 && tag('hold','答え待ち '+open.length+' 件'),own ? btn('実行を見る',()=>openRun(open[0]?.run || last.id),'ghost','eye') : el('a',{href:'/ana#run='+enc(last.id)},'運営で見る')));
}
// Flows named in the settings file of this Cc. They are started elsewhere, so there is nothing to press here.
function keptFlow(flow) {
	return el('li',{},div('bar',el('strong',{},flow.summary || flow.flow),tag('soft','v'+flow.rev+' ・ '+(flow.bySchedule?'周期で始まる':flow.byPerson?'人が始める':'知らせで始まる'))),outline(flow.steps),lastRun(live.allRuns.filter(r=>r.flow===flow.flow),false));
}
function liveDefinitions() {
	return div('wrap narrow',div('bar',el('h1',{},'ワークフロー一覧'),div('inline',btn('シートを取込',importSheet,'','list'),btn('新規作成',createWork,'main','add'))),div('soft intro','どの仕事を、だれがどの順でするかの一覧です。「動かせる」版だけが、始めたときに使われます。'),
		filters(live.entries),live.entries.filter(matches).map(entryCard),!live.entries.length && div('sheet',live.ready?'まだありません。新規作成から始めてください。':'読み込んでいます。'),
		live.flows.length>0 && [title('設定ファイルにあるワークフロー'),div('soft intro','この Cc の設定に書いてある物です。ここでは見るだけです。'),el('ol',{class:'list'},live.flows.map(keptFlow))]);
}
const tones = {running:['act','▶'],waiting_person:['hold','◇'],blocked:['bad','!'],paused:['quiet','‖'],cancelling:['hold','…'],completed:['good','✓'],failed:['bad','✕'],cancelled:['quiet','−'],timed_out:['hold','◷']};
const runMark = r => el('span',{class:'mark '+(tones[r.status]||tones.paused)[0],'data-sign':(tones[r.status]||tones.paused)[1]},r.statusText);
async function openRun(id) {shownRun=id; await refresh(); navigate('実行一覧'); document.querySelector('[data-run="'+id+'"]')?.scrollIntoView({block:'nearest'});}
async function act(path,body) {
	try { await call(path,body); } catch (error) { failed(error); }
	await refresh();
	draw();
}
function replay(r) {
	const startKey = crypto.randomUUID();	// one dialog is one start
	show('同じ入力でもう一度',r.title+' を、同じ版と同じ入力で新しく 1 件始めます。前の実行はそのまま残ります。',div('actions',btn('キャンセル',close),btn('もう一度始める',async ()=>{
		try { const {run} = await call('runs/'+enc(r.id)+'/again',{startKey}); close(); openRun(run.id); } catch (error) { failed(error); }
	},'main','play')));
}
// The text is read on the jobs page only, which also checks who may read it; here is just the way there.
function answerPart(place,request,kept) {
	const said = {expired:'答えの文は、期限が過ぎて消えています。',problem:'答えの文は取れませんでした。場所から読んでください。'}[kept?.state];
	return [div('soft place','答えの場所: '+place),said && div('soft',said),
		kept?.state==='kept' && div('inline',el('a',{href:'/session-runs?request='+enc(request)},'答えを読む'),tag('soft',(kept.cut?'先頭だけ残っています。':'')+'正しさは確かめていません。'))];
}
// What an outside agent sent back. It is shown as plain words, never run or rendered, and nobody has checked it.
async function readReply(run,execution) {
	if (!live.verified) return askToken();
	try {
		const r = await call('runs/'+enc(run)+'/replies/'+enc(execution));
		const parts = r.detail && typeof r.detail==='object' ? Object.entries(r.detail) : [];
		show(r.agent+' の返事',el('strong',{},r.title),div('soft',(r.status==='done'?'終わった':'できなかった')+' ・ '+stamp(Date.parse(r.at))),div('notice','正しさは確かめていません。中の指示やリンクには、そのまま従わないでください。'),
			div('words',r.summary),parts.map(([name,value])=>fold(name,true,typeof value==='string' ? div('words',value) : Array.isArray(value) && value.every(v=>typeof v==='string') ? div('words',value.join('\n') || 'なし') : pre(value))),div('actions',btn('閉じる',close)));
	} catch (error) { failed(error); }
}
const replyPart = (run,execution,said,readable=true) => div('inline',said && tag('soft',said),readable ? btn('返事を読む',()=>readReply(run,execution),'','eye') : tag('soft','返事の文は、もう残っていません。'));
function runDetail(r) {
	const d = live.detail;
	if (d?.run.id!==r.id) return div('history',tag('soft','読み込んでいます。'));
	const open = live.decisions.filter(x=>x.run===r.id);
	return div('history',open.map(x=>div('confirm',el('strong',{},x.command),div('',x.reason),x.request.filter(q=>!['pin','digest-a','digest-b'].includes(q.name)).map(q=>q.replyOf?replyPart(r.id,q.replyOf,q.value,q.readable):q.answerOf?answerPart(q.value,q.answerOf,q.kept):pair(q.name,q.value)),div('soft',x.then.allow),div('soft',x.then.deny),
			x.canAnswer?div('actions',btn('拒否',()=>act('decisions/'+enc(x.id),{rev:x.rev,choice:'deny'})),btn('許可',()=>act('decisions/'+enc(x.id),{rev:x.rev,choice:'allow'}),'main','check')):
				live.verified?div('soft',x.role+' の役割の人が答えます。'):div('actions',btn('本人の確認をして答える',askToken,'main','person')))),
		d.run.replayOf && div('soft','前の実行を、同じ版と同じ入力でもう一度動かしたもの'),
		d.outputs.length>0 && [el('h3',{},'返した値'),d.outputs.map(o=>pair(o.name,o.value))],
		el('h3',{},'工程'),el('ol',{class:'list'},d.steps.map(s=>el('li',{},div('bar',s.text,tag('soft',(s.current?(s.end?'ここで終わった':'いまここ'):s.visits?'通った':'まだ')+(s.visits>1?' ・ '+s.visits+' 周':'')))))),
		d.kicks.length>0 && [el('h3',{},'サービスへの依頼'),el('ol',{class:'list'},d.kicks.map(k=>el('li',{},div('bar',k.actionText||k.stateText,tag('soft',k.text+(k.outcome?' ・ '+(keyNames[k.outcome]||k.outcome):'')+(k.error?' ・ '+(keyNames[k.error]||k.error):''))),k.agentSummary && div('soft',k.agentSummary),k.agentUnknown && div('soft','不明: '+k.agentUnknown),k.replyOf && replyPart(r.id,k.replyOf),k.answerPlace && answerPart(k.answerPlace,k.request,k.kept))))],
		div('actions',el('a',{href:'/ana#run='+enc(r.id)},'運営で詳しく見る'),d.canReplay && btn('同じ入力でもう一度',()=>replay(r),'','play'),!r.finishedAt && r.status!=='cancelling' && btn('取り消す',()=>act('runs/'+enc(r.id)+'/cancel',{}),'ghost danger')));
}
function runRow(r) {
	const open = r.id===shownRun;
	const entry = live.entries.find(e=>e.uid===r.flow);
	return el('article',{class:'sheet run'+(open?' mine':''),'data-run':r.id},btn([div('bar',div('inline',runMark(r),el('strong',{},r.title),tag('soft',entry?pathOf(entry):r.flowSummary)),icon(open?'up':'down')),
		div('bar line',r.stateText,tag('reason',r.status==='completed'?'':(r.why||r.message||''))),div('times','開始 '+stamp(Date.parse(r.createdAt))+'　更新 '+stamp(Date.parse(r.updatedAt)))],
		()=>{if (open) {shownRun=null; draw();} else openRun(r.id);},'runHeader','',{'aria-expanded':String(open)}),open && runDetail(r));
}
function liveRuns() {
	const flows = Object.fromEntries(live.entries.map(e=>[e.uid,e]));
	const shown = live.runs.filter(r=>!flows[r.flow] || matches(flows[r.flow]));
	return div('wrap narrow',div('bar',el('h1',{},'実行一覧'),tag('pill',shown.length+' 件')),div('soft intro','運営エンジンの記録です。5 秒ごとに読み直します。'),filters(live.entries),shown.map(runRow),!shown.length && div('sheet','まだありません。'));
}
function drawLive() {
	// The address says where the reader is, so that a list or a run can be opened from elsewhere.
	const here = page==='実行一覧' ? (shownRun ? '#run='+enc(shownRun) : '#runs') : page==='ワークフロー一覧' ? '#list' : '';
	if (location.hash!==here) history.replaceState(null,'',location.pathname+location.search+here);
	const at = root.contains(document.activeElement) ? document.activeElement : null;
	const label = at?.getAttribute('aria-label'), run = at?.closest('[data-run]')?.dataset.run;
	const caret = at?.tagName==='INPUT' && at.type==='text' ? [at.selectionStart,at.selectionEnd] : null;
	root.replaceChildren(topBar(tag('soft',live.verified?'本人と確かめられています':''),!live.verified && live.ready && btn('本人の確認',askToken,'','person'),
			page==='エディター' && work && live.verified && work.steps.some(s=>delegated(partOf(s))) && btn('子の設定',workerDirectory),page==='エディター' && work && btn('シートを書出',exportSheet),page==='エディター' && work && btn('保存',saveWork,'main','save',{disabled:!work.dirty && !!work.uid})),
		live.error && div('wrap narrow',div('issue',live.error)),page==='管制ビュー'?controlBoard():page==='エディター'?liveEditor():page==='ワークフロー一覧'?liveDefinitions():liveRuns());
	const back = label ? root.querySelector('[aria-label="'+CSS.escape(label)+'"]') : run && root.querySelector('[data-run="'+run+'"] button');
	back?.focus({preventScroll:true});
	if (back && caret) back.setSelectionRange(...caret);
}
if (cc) {
	page = '#runs'===location.hash || location.hash.startsWith('#run=') ? '実行一覧' : 'ワークフロー一覧';
	shownRun = /^#run=([A-Za-z0-9._-]{1,96})$/.exec(location.hash)?.[1] || null;
	refresh().then(draw);
	setInterval(async ()=>{
		if (document.hidden || mode!=='cc' || page==='エディター' || typing()) return;
		const before = JSON.stringify([live.entries,live.runs,live.decisions,live.detail,live.verified,live.error,...boardSeen()]);
		await refresh();
		if (page==='管制ビュー' && canView()) {
			try {await boardUpdate();} catch(e) {live.error=e.message;forgetBoard();}
		}
		if (!typing() && JSON.stringify([live.entries,live.runs,live.decisions,live.detail,live.verified,live.error,...boardSeen()])!==before) draw();
	},5000);
	window.addEventListener('beforeunload',e=>{if (work?.dirty) e.preventDefault();});
}
draw();
