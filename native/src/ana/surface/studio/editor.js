function edit(change,id=selected) {
	change(draft);
	selected = id;
	latest = null;
	unfolded = true;
	draw();
}
// On a phone the detail opens under its card, and starts folded so that the whole flow is seen first.
const narrow = matchMedia('(max-width: 780px)');
let unfolded = !narrow.matches;
narrow.addEventListener('change',()=>{unfolded=unfolded || !narrow.matches; draw();});
function focusStep(id) {
	unfolded = true;
	selected = id;
	draw();
	const target = document.querySelector('.mine');
	target.focus({preventScroll:true});
	target.scrollIntoView({block:narrow.matches?'start':'nearest'});
}
function foldStep() {
	unfolded = false;
	draw();
	const target = document.querySelector('.mine');
	target.focus({preventScroll:true});
	target.scrollIntoView({block:'nearest'});
}
// Approval is a view of decision. Move and delete it with its external action.
function groups() {
	return draft.order.filter(id => id !== 'owner');
}
function replaceOrder(order,id) {
	edit(d=>{d.order = order.flatMap(k => k==='send' ? ['owner','send'] : [k]);},id);
}
function insert(at) {
	const list = groups();
	const options = receiptIds.filter(k => k!=='owner' && !draft.order.includes(k));
	const entries = options.map(id => btn([tile(id),div('grow',typeTag(id),nameOf(id),div('soft',id==='send'?'本人承認付き・模擬のみ':steps[id][3])),icon('add')],()=>{
		close();
		list.splice(at,0,id);
		replaceOrder(list,id);
		focusStep(id);
	},'choice'));
	show('ステップを追加',div('soft','合成カタログ ・ 各機能は一度まで'),entries.length ? entries : '追加できる機能はありません');
}
function arrange(id) {
	const key = id === 'owner' ? 'send' : id;
	const list = groups(), i = list.indexOf(key);
	function move(delta) {
		list.splice(i,1);
		list.splice(i+delta,0,key);
		replaceOrder(list,id);
		focusStep(id);
	}
	return div('bar tools',div('inline',btn('上へ',()=>move(-1),'','up',{disabled:i<=1}),
		btn('下へ',()=>move(1),'','down',{disabled:i===list.length-1})),
		btn('削除',()=>show('ステップを削除',nameOf(key)+(key==='send'?'（本人承認を含む）':''),
			div('actions',btn('キャンセル',close),btn('削除する',()=>{
				close();
				list.splice(i,1);
				replaceOrder(list,list[i-1]);
			},'danger'))),'ghost danger'));
}
function settings(id) {
	if (isGame(draft)) {
		if (id==='evaluate') return modelInfo(true);
		return [pair('入力',id==='game'?'登録 ID ・ 版 ・ 目的':nameOf(draft.order[draft.order.indexOf(id)-1])),
			pair('出力',({game:'登録ゲーム',play:'Pending',observe:'観測と証跡',report:'合成評価'})[id])];
	}
	if (id === 'start') return [pair('きっかけ','Qs ・ レシート確定'),pair('出力','event · id'),pair('回数','レシートごとに一度')];
	if (id === 'owner') return [pair('承認者','本人 ・ 必須'),pair('確認内容','1,280円 → shopping-line'),pair('有効期限','5 分（契約値）'),pair('却下時','中止')];
	if (id === 'ai') return modelInfo();
	const allowed = sources(draft,id);
	const values = allowed.map(k=>[k,nameOf(k)+' ・ '+field(id)]);
	const from = draft.links[id];
	const output = Object.keys(outputs[id])[0];
	return [
		el('label',{},'入力 ・ '+field(id)+' / id',select('入力元',[['','未接続'],...values],allowed.includes(from)?from:'',
			v=>edit(d=>{d.links[id]=v;}))),
		pair('出力',output ? output+' · id' : success[id]),
		id === 'check' && el('label',{},'条件を満たさない場合',select('条件外',[['stop','中止する'],['error','失敗として記録']],
			draft.excluded,v=>edit(d=>{d.excluded=v;}))),
		id === 'send' && pair('登録先','shopping-line ・ 本人承認必須'),
		id === 'verify' && pair('照合','1 秒ごと・最大 6 回')
	];
}
function micro(bad) {
	const id = selected;
	const note = input('要約',describe(draft,id),80,v=>{
		draft.notes[id]=v;
		if (!bad[id]) document.getElementById('desc-'+id).textContent=describe(draft,id);
	});
	const pos = draft.order.indexOf(id);
	const next = draft.order[pos+1];
	const state = states[id];
	const tech = isGame(draft) ? {simulationOnly:true,step:id,inputs:draft.inputs} : state ? {subject:state.ask,...example.pins[state.ask],contract:actions[state.ask]} :
		id==='ai' ? {simulationOnly:true,model:null,provider:null} : id==='owner' ? states.send.decision : example.flow.start;
	const events = latest?.history.filter(e=>e.step===id) || [];
	return el('aside',{class:'sheet detail',tabindex:-1},
		div('bar',tag('eyebrow','ステップ '+numbered(pos)),btn('たたむ',foldStep,'mobile ghost','up')),
		div('inline section',tile(id),div('',typeTag(id),el('h3',{},nameOf(id)))),
		bad[id] && div('issue',bad[id]),
		el('label',{},'要約',note),
		fold(kind(id)==='ai'?'AIへの委託の設定':id==='owner'?'承認の設定':'入出力と接続',true,settings(id),
			pair(id==='check'?'条件に一致':'次のステップ',next?nameOf(next):'完了')),
		fold('テスト結果',!!events.length,events.length?events.map(e=>div('pair',mark(e.kind),e.text)):tag('soft','このステップは未実行です')),
		permissionDetails(draft,id),fold('技術詳細',false,pre(tech)),id!=='start' && !isGame(draft) && arrange(id));
}
function macro(bad) {
	const list = groups();
	const cards = draft.order.flatMap((id,i)=>{
		const valid = !bad[id];
		const active = id===selected;
		const last = latest?.history.findLast(e=>e.step===id);
		const card = btn([tag('number',numbered(i)),tile(id),div('grow',
			div('inline',tag('type '+kind(id),steps[id][1]),last && mark(last.kind)),
			el('strong',{},nameOf(id)),el('div',{class:valid?'soft':'issue',id:'desc-'+id},bad[id]||describe(draft,id))),icon(!narrow.matches?'right':active && unfolded?'up':'down')],
			()=>narrow.matches && active && unfolded?foldStep():focusStep(id),'sheet card '+(active?'mine ':'')+(valid?'':'invalid'),'',{'aria-current':active?'step':null,'aria-expanded':narrow.matches?String(active && unfolded):null,'data-step':id});
		const at = list.indexOf(id)+1;
		const gap = div('gap',id!=='owner' && !isGame(draft) && draft.order.length < receiptIds.length && btn('',()=>insert(at),'plus','add',{'aria-label':nameOf(id)+'の後に追加'}),
			id==='check' && tag('branch','条件外 → '+(draft.excluded==='stop'?'中止':'失敗')));
		return [card,narrow.matches && active && unfolded && micro(bad),gap];
	});
	return div('column',div('bar',title('ワークフロー'),tag('soft',draft.order.length+' ステップ')),cards,div('end','完了'));
}
function editor() {
	if (reserved(draft)) return div('wrap narrow',div('bar heading',el('h1',{},pathOf(draft)),
		btn('名前を変更',rename)),div('sheet',title('Revisor 契約待ち'),pair('識別子',draft.uid),
		pair('版','v'+draft.rev),'権限と型付き定義が届くまで起動できません。',fold('構造化データ',false,pre(draft))));

	const bad = problems(draft);
	const valid = !Object.keys(bad).length;
	const prompt = input('文章で作成',promptText,160,v=>{promptText=v;});
	prompt.placeholder = '例：レシートの合計を共有';
	function suggest() {
		const candidate = propose(promptText);
		if (!candidate) return show('文章からの案（模擬）','「レシートの合計を共有」など、合成例の内容を入力してください。');
		review(candidate,'案を複製して編集',()=>loadCopy(candidate));
	}
	prompt.onkeydown = e=>{if(e.key==='Enter' && !e.isComposing) suggest();};
	return div('wrap',
		div('bar heading',div('inline',el('h1',{},tag('group',draft.group+'/'),draft.title),
			btn('名前を変更',rename,'ghost small'),tag('pill','下書き v'+draft.rev)),
			div('inline',valid?tag('valid',icon('check'),'接続確認済み'):tag('issue',Object.keys(bad).length+' 件の接続エラー'),
				btn('プレビュー',()=>review(draft),'ghost','eye'))),
		isGame(draft)?div('notice','合成テスト専用 ・ Ingenium とモデルは未接続'):div('prompt',icon('spark'),prompt,btn('カード案を作る（模擬）',suggest,'tinted')),
		div('grid',macro(bad),!narrow.matches && micro(bad)));
}
