const paths = {
	logo:'M3 8l9-5 9 5-9 5zM3 12l9 5 9-5M3 16l9 5 9-5',
	bolt:'M14 2 4 14h7l-1 8 10-12h-7z',
	receipt:'M5 21V3l3 1.5L12 3l4 1.5L19 3v18l-3-1.5-4 1.5-4-1.5zM9 9h6M9 13h4',
	split:'M5 3v11q0 5 5 5h9m-4-4 4 4-4 4M5 13q0-6 6-6h8m-4-4 4 4-4 4',
	yen:'M5 4l7 9 7-9M6 12h12M6 16h12M12 12v9',
	spark:'M10 3q1 9 9 10-8 1-9 9-1-8-8-9 7-1 8-10zM19 2v6m-3-3h6',
	person:'M4 21v-2a6 6 0 0 1 6-6h2M14 7a4 4 0 1 1-8 0 4 4 0 0 1 8 0M14 17l3 3 5-7',
	send:'m3 10 18-7-7 18-3-8zM11 13 21 3',
	check:'M21 12a9 9 0 1 1-9-9q2 0 4 1M8 11l4 4L21 5',
	play:'M6 4v16l14-8z', add:'M5 12h14M12 5v14', down:'m6 9 6 6 6-6',
	up:'m6 15 6-6 6 6', right:'m9 6 6 6-6 6', close:'M6 6l12 12M6 18 18 6',
	save:'M4 4h13l3 3v13H4zM8 4v6h8V4M8 20v-6h8v6',
	list:'M8 6h13M8 12h13M8 18h13M3 6h.5M3 12h.5M3 18h.5',
	eye:'M2 12Q12-4 22 12 12 28 2 12M15 12a3 3 0 1 1-6 0 3 3 0 0 1 6 0'
};
function icon(name) {
	const ns = 'http://www.w3.org/2000/svg';
	const svg = document.createElementNS(ns,'svg');
	const path = document.createElementNS(ns,'path');
	svg.setAttribute('viewBox','0 0 24 24');
	svg.setAttribute('aria-hidden','true');
	path.setAttribute('d',paths[name]);
	svg.append(path);
	return svg;
}
const div = (cls,...kids) => el('div',{class:cls},...kids);
const tag = (cls,...kids) => el('span',{class:cls},...kids);
const btn = (label,on,cls='',pic='',props={}) => el('button',{class:cls,on,...props},pic && icon(pic),label);
const fold = (title,open,...kids) => el('details',{open},el('summary',{},title),...kids);
const title = text => el('h2',{},text);
const pre = value => el('pre',{},JSON.stringify(value,null,2));
const pair = (label,value) => div('pair',tag('soft',label),value);
const kind = id => id==='evaluate'?'ai':id==='play'?'send': ['ai','owner','send'].includes(id) ? id : 'standard';
const tile = id => tag('tile '+kind(id),icon(steps[id][2]));
const typeTag = id => tag('type '+kind(id),icon(steps[id][2]),steps[id][1]);
function mark(status) {
	const [text,color,sign] = conditions[status];
	return el('span',{class:'mark '+color,'data-sign':sign},text);
}
function select(label,options,value,changed) {
	const node = el('select',{'aria-label':label},options.map(([v,t])=>el('option',{value:v,selected:v===value},t)));
	node.onchange = () => changed(node.value);
	return node;
}
function input(label,value,max,update) {
	const node = el('input',{'aria-label':label,value,maxlength:max,autocomplete:'off'});
	node.oninput = () => update(node.value);
	return node;
}
function permissionDetails(d,stepId=null) {
	const rows = requirements(d).filter(r=>!stepId || states[stepId]?.ask===r.operation);
	if (!rows.length && !isGame(d)) return null;
	return fold('必要な権限',false,
		isGame(d) && div('soft','参照・scope 未設定 ・ 実行不可'),
		rows.map(r=>div('grant',pair('操作',r.operation),pair('scope',r.scope.join(' / ')),
			pair('credentialRef',r.credentialRef),pair('承認',r.approval==='human'?'本人承認が必要':'不要'))),
		div('soft','合成参照 ・ 資格未発行 ・ 有効期限なし'));
}
function modelInfo(game=false) {
	if (game) return div('model',pair('提供元','未設定'),pair('モデル','未設定'),pair('目的',steps.evaluate[3]),
		pair('結果型','評価・良点・改善点・不確実性'),pair('再検証','4欄と観測の根拠が必要'),div('soft','合成結果のみ ・ 呼び出しなし'));
	return div('model',pair('提供元','未設定'),pair('モデル','未設定'),pair('目的',steps.ai[3]),
		pair('結果型','boolean（合成）'),pair('再検証','型が一致した場合のみ再開'),
		div('soft','登録モデルなし・呼び出しなし'));
}
const dialog = document.querySelector('dialog');
const close = () => dialog.close();
function show(label,...kids) {
	dialog.replaceChildren(div('bar',title(label),btn('',close,'ghost','close',{'aria-label':'閉じる'})),...kids.flat());
	if (!dialog.open) dialog.showModal();
	dialog.scrollTop = 0;
}
const numbered = i => String(i+1).padStart(2,'0');
const root = document.getElementById('studio');
let draft = sample(), selected = 'check', page = 'エディター', promptText = '', opened = null;
const copies = [];
let latest = null;
function navigate(next) {
	page = next;
	filterGroup = '';
	filterName = '';
	draw();
	window.scrollTo(0,0);
}
function review(d,action,on) {
	const data = reserved(d) ? d : projection(d);
	show('定義プレビュー',div('bar',el('strong',{},pathOf(d)),tag('pill','v'+d.rev+' ・ 非公開')),
		pair('識別子',d.uid),reserved(d) ? 'Revisor 契約待ち ・ 起動不可' : isGame(d)?'Ingenium 未接続 ・ 模擬のみ':'本人限定（模擬）・ 初期オフ',
		el('ol',{},d.order.map(id => el('li',{},nameOf(id),'　',tag('soft',describe(d,id))))),
		d.order.includes('check') && pair('条件外',d.excluded==='stop'?'中止':'失敗'),
		d.order.includes('ai') && div('soft','AI判断は模擬の観測点のみ。flow には含めません。'),
		data ? fold('構造化データ',false,pre(data)) : div('issue',Object.values(problems(d)).join(' / ')),
		on && div('actions',btn('キャンセル',close),btn(action,()=>{close(); on();},'main','check',{disabled:!data})));
}
