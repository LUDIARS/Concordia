const prefix = 'concordia.studio.v1.';
function stored() {
	const records = [];
	try {
		for (const key of Object.keys(localStorage).filter(k=>k.startsWith(prefix))) {
			try {
				const d = JSON.parse(localStorage.getItem(key));
				if (accepted(d) || reserved(d)) records.push(d);
			} catch { /* Never repair or overwrite a foreign or malformed draft. */ }
		}
	} catch { return null; }
	return records.sort((a,b)=>b.rev-a.rev);
}
function taken(d,records) {
	return [sample(),foundation,autoplay,...records].some(x=>x.uid!==d.uid && normalized(pathOf(x))===normalized(pathOf(d)));
}
function rename() {
	const group = input('グループ名',draft.group,48,()=>{});
	const name = input('ワークフロー名',draft.title,48,()=>{});
	const issue = div('issue');
	show('名前を変更',el('label',{},'グループ名',group),el('label',{},'ワークフロー名',name),
		div('soft','グループは分類のみ。過去の実行には元の名前が残ります。'),pair('識別子',draft.uid),issue,
		div('actions',btn('変更',()=>{
			const d = {...draft,group:group.value.trim(),title:name.value.trim()};
			if (!validName(d.group) || !validName(d.title)) {
				issue.textContent = '各48文字以内で入力してください。「/」は使えません。';
			} else if (taken(d,stored()||[])) issue.textContent = '同じグループにこの名前があります。';
			else {close(); edit(x=>Object.assign(x,d));}
		},'main')));
}
function save() {
	const snapshot = structuredClone(draft);
	const records = stored() || [];
	if (taken(snapshot,records)) return show('同名の定義があります','グループ名かワークフロー名を変更してください。',btn('名前を変更',rename));
	snapshot.rev = Math.max(snapshot.rev,...(snapshot.uid===sample().uid?[aiExample.rev]:[]),...records.filter(d=>d.uid===snapshot.uid).map(d=>d.rev))+1;
	review(snapshot,'この端末に新しい版を保存',async ()=>{
		try {
			await navigator.locks.request(prefix+'save',()=>{
				const key = prefix+snapshot.uid+'.'+snapshot.rev;
				if (localStorage.getItem(key)!==null || taken(snapshot,stored()||[])) throw new Error();
				localStorage.setItem(key,JSON.stringify(snapshot));
			});
		} catch { return show('保存できません','同名の版、ブラウザーの保存設定と空き容量を確認してください。編集内容は残っています。'); }
		draft = snapshot;
		navigate('ワークフロー一覧');
	});
}
let filterGroup = '', filterName = '';
function matches(d) {
	return (!filterGroup || d.group===filterGroup) && (!filterName || d.title===filterName);
}
function filters(defs) {
	const options = (values,all) => [['',all],...Array.from(new Set(values)).sort().map(n=>[n,n])];
	const group = select('グループで絞り込み',options(defs.map(d=>d.group),'全グループ'),filterGroup,
		v=>{filterGroup=v; filterName=''; draw();});
	const titles = defs.filter(d=>!filterGroup || d.group===filterGroup).map(d=>d.title);
	const name = select('名前で絞り込み',options(titles,'全ワークフロー'),filterName,v=>{filterName=v; draw();});
	return div('filters',group,name);
}
function loadCopy(d) {
	copies.unshift(draft);
	draft = structuredClone(d);
	selected = draft.order.includes('ai')?'ai':draft.order[1] || 'start';
	latest = null;
	unfolded = true;
	navigate('エディター');
}
function definitions() {
	const records = stored();
	function row(d,label) {
		return div('sheet bar',div('',el('strong',{},pathOf(d),' ・ v'+d.rev),div('soft',label+(reserved(d)?' ・ 起動不可':' ・ '+d.order.length+' ステップ'))),
			div('inline',btn('確認して読込',()=>review(d,'複製して編集',()=>loadCopy(d)),'','eye'),
				!reserved(d) && btn('ファイル起動',()=>fromFile(d),'','play')));
	}
	return div('wrap narrow',div('bar',el('h1',{},'ワークフロー一覧'),btn('新規作成',()=>{
		const start = sample();
		start.uid = newId();
		start.title = '新しいワークフロー';
		start.order = ['start'];
		loadCopy(start);
	},'main','add')),div('soft','非公開 ・ 読み込むと新しい作業コピーを作ります'),
		filters([...(records||[]),sample(),foundation,autoplay,...copies]),
		title('この端末'),records?.filter(matches).length ? records.filter(matches).map(d=>row(d,'保存済み')) : records ? '保存された版はありません' : '保存領域を利用できません',
		title('合成サンプル'),matches(sample()) && row(sample(),'本人限定 ・ 初期オフ'),matches(foundation) && row(foundation,'Revisor 契約待ち'),
		matches(autoplay) && row(autoplay,'Ingenium 未接続 ・ 模擬のみ'),
		copies.length>0 && title('このタブでの編集中の控え'),
		copies.filter(matches).map(d=>btn(pathOf(d)+' を復元',()=>loadCopy(d),'choice')));
}
function testDialog() {
	const options = [['ok','通常'],...Object.entries(stopAt).filter(([k,id])=>k!=='owner' && draft.order.includes(id))
		.map(([k])=>[k,conditions[k][0]+' ・ '+conditions[k][3]])];
	const picker = select('テスト条件',options,'ok',()=>{});
	show('テスト実行',el('h3',{},isGame(draft)?steps.game[3]:'合成レシート ・ 1,280円'),tag('soft','このタブのみ。実送信・モデル呼び出しなし。'),
		el('label',{},'シナリオ',picker),
		draft.order.includes('send') && div('notice','外部アクションの前に本人の模擬承認が必要です。'),
		div('actions',btn('キャンセル',close),btn('模擬実行',()=>{
			close();
			latest = simulate(draft,picker.value);
			runs.unshift(latest);
			opened = latest.id;
			navigate('実行一覧');
		},'main','play')));
}
const stamp = ms => new Date(ms).toLocaleString('ja-JP',{hour12:false});
function historyView(r) {
	const more = (deny=false)=>{
		resume(r,deny);
		opened = r.id;
		draw();
		document.querySelector('[data-run="'+r.id+'"]').scrollIntoView({block:'nearest'});
	};
	const canResume = ['play','evaluate','model','error','dependency','ai','time','running','input'].includes(r.status);
	return div('history',div('bar',tag('soft','定義 ID ・ '+r.definition.uid),btn('状態照会',()=>inspectRun(r),'','eye')),
		r.status==='owner' && permissionDetails(r.definition,'send'),
		r.status==='owner' && div('confirm',el('strong',{},'模擬送信 ・ 1,280円 → shopping-line'),
			div('actions',btn('却下',()=>more(true)),btn('模擬承認して再開',()=>more(),'main','person'))),
		canResume && div('actions',btn((r.status==='play'?'合成観測を追加':r.status==='evaluate'?'合成評価を確認':r.status==='error'?'照合':r.status==='model'?'型を再検証':'確認')+'して模擬再開',()=>more(),'main','play')),
		isGame(r.definition) && fold('AIへの委託の設定',r.current==='evaluate',modelInfo(true)),
		r.definition.order.includes('ai') && fold('AIへの委託の設定',r.current==='ai',modelInfo()),
		el('h3',{},'ステップ履歴'),
		el('ol',{class:'list'},r.history.map(e=>el('li',{},
			div('bar',div('inline',tag('number',numbered(e.seq-1)),typeTag(e.step),el('strong',{},nameOf(e.step))),
				div('inline',mark(e.kind),tag('soft',stamp(e.at)))),
			div('result',e.text),
			e.detail && (conditions[e.kind][1]==='bad' ? fold('エラー詳細',false,e.detail) : div('soft',e.detail))))));
}
function runCard(r) {
	const d = r.definition;
	const open = r.id===opened;
	const pending = conditions[r.status];
	const count = r.status==='ok' ? r.done+'/'+d.order.length : r.done+' 処理済み ・ 総数未確定';
	return el('article',{class:'sheet run'+(open?' mine':''),'data-run':r.id},
		btn([div('bar',div('inline',mark(r.status),el('strong',{},pathOf(d)),tag('soft','v'+d.rev+' ・ #'+r.id)),
			icon(open?'up':'down')),
			div('bar line',div('inline',typeTag(r.current),nameOf(r.current),tag('soft',count)),tag('reason',pending[3]+' → '+pending[4])),
			div('times','開始 '+stamp(r.started)+'　更新 '+stamp(r.updated))],
		()=>{opened=open?null:r.id; draw(); document.querySelector('[data-run="'+r.id+'"] button').focus({preventScroll:true});},
		'runHeader','',{'aria-expanded':String(open)}),open && historyView(r));
}
function runList() {
	const visible = runs.filter(r=>matches(r.definition));
	return div('wrap narrow',div('bar',el('h1',{},'実行一覧'),tag('pill',visible.length+' 件')),
		div('soft intro','合成イベント ・ このタブのみ ・ 時刻は端末の現地時間'),filters(runs.map(r=>r.definition)),visible.map(runCard));
}
function topBar(...tools) {
	const swap = (key,label)=>btn(label,()=>{mode=key; page=key==='cc'?'ワークフロー一覧':'エディター'; navigate(page);},'swap','',{'aria-pressed':String(mode===key)});
	return div('mast',div('bar nav',
		el('nav',{},['エディター','ワークフロー一覧','実行一覧',cc && mode==='cc' && canView() && '管制ビュー'].filter(Boolean).map(k=>btn(k,k==='管制ビュー'?showBoard:()=>navigate(k),'ghost','',{'aria-current':k===page?'page':null}))),
		div('inline',cc && div('swaps',swap('cc','この Cc'),swap('sample','見本')),tools)));
}
function draw() {
	if (mode==='cc') return drawLive();
	const disabled = !accepted(draft);
	root.replaceChildren(topBar(tag('pill','模擬専用'),page==='エディター' && btn('保存',save,'','save',{disabled:disabled && !reserved(draft)}),
			page==='エディター' && btn('テスト',testDialog,'main','play',{disabled})),
		page==='エディター'?editor():page==='ワークフロー一覧'?definitions():runList());
}
