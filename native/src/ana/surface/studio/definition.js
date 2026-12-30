// Editable projection of the pinned synthetic ANA catalog. No executable imports.
const steps = {
	start: ['レシートが確定したら', 'トリガー', 'bolt', 'Qs の確定通知を受け取る'],
	extract: ['合計金額を取得', '決定的処理', 'receipt', '確認済みの合計だけを取得'],
	check: ['共有条件を確認', '条件', 'split', '確定済み・私用・日本円'],
	render: ['金額を整形', '決定的処理', 'yen', '円単位で「1,280円」に整形'],
	ai: ['共有可否を判断', 'AIに委託', 'spark', '共有条件との一致の判定を、外のノードへ頼む（模擬）'],
	owner: ['本人が内容を確認', '人間承認', 'person', '送信前に金額と登録先を確認'],
	send: ['買い物LINEへ共有', '外部アクション', 'send', '登録先に合計のみ・模擬送信'],
	verify: ['受付結果を確認', '決定的処理', 'check', '受理の記録を確認・到着は未確認']
};
const receiptIds = Object.keys(steps);
Object.assign(steps,{
	game:['登録ゲームを指定','トリガー','bolt','demo-game ・ 1.0.0 ・ ゴールに到達'],
	play:['自動プレイを依頼','外部アクション','play','Ingenium CLI 想定 ・ 模擬のみ'],
	observe:['観測と証跡を確認','決定的処理','receipt','到達記録と操作ログを照合'],
	evaluate:['目的に沿って評価','AIに委託','spark','ゴール到達の成否と改善点の評価を、外のノードへ頼む'],
	report:['呼出元に結果を表示','決定的処理','list','評価と不確実性を含む合成結果']
});
const isGame = d => d?.binding==='ingenium-autoplay';
const nameOf = id => steps[id][0];
const own = (obj, id) => Object.hasOwn(obj, id);
const actions = Object.fromEntries(example.catalogs.flatMap(c => c.answers.map(a => [a.subject, a])));
const states = Object.fromEntries(example.flow.states.filter(s => s.ask).map(s => [s.id, s]));
const success = {extract:'ready', check:'eligible', render:'formatted', send:'accepted', verify:'sent'};
const outputs = {start:example.catalogs[0].tells[0].fields};
for (const [id, s] of Object.entries(states)) {
	outputs[id] = actions[s.ask].outcomes.find(o => o.name === success[id]).gives;
}
const actionIds = d => d.order.filter(id => own(states, id));
const sample = () => structuredClone(receipt_total_line);
const reserved = d => d?.uid===foundation.uid &&
	sameValue({...d,title:foundation.title,group:foundation.group,rev:1},foundation) && d.binding===null && d.access===null &&
	Array.isArray(d.order) && !d.order.length && d.schema===1 && d.active===false &&
	Number.isSafeInteger(d.rev) && d.rev>0 && validName(d.group) && validName(d.title);
const describe = (d,id) => d.notes[id] || steps[id][3];
const field = id => Object.keys(actions[states[id].ask].needs).find(k => k !== 'route');
function sources(d,id) {
	const key = field(id);
	const need = actions[states[id].ask].needs[key];
	return d.order.slice(0,d.order.indexOf(id)).filter(src => outputs[src]?.[key]?.type === need.type);
}
function problems(d) {
	if (isGame(d)) return {};
	const bad = {};
	if (!d.title.trim()) bad.start = '名前を入力してください';
	if (!actionIds(d).length) bad.start = '処理を追加してください';
	for (const id of actionIds(d)) {
		if (!sources(d,id).includes(d.links[id])) bad[id] = '入力「' + field(id) + '」を前の処理から接続してください';
	}
	if (d.order.includes('send') && d.order[d.order.indexOf('send')-1] !== 'owner') bad.send = '直前に本人の承認が必要です';
	if (d.order.includes('ai') && d.order.indexOf('check') !== d.order.indexOf('ai')-1) bad.ai = '共有条件の直後に置いてください';
	return bad;
}
// Only known IDs and scalars survive a storage read. The AI marker never becomes an ask.
const pathOf = d => d.group+'/'+d.title;
const normalized = v => v.normalize('NFKC').trim().toLowerCase();
const validName = v => typeof v==='string' && normalized(v).length>0 && v.length<=48 &&
	/^[\p{L}\p{M}\p{N} ._ー・-]+$/u.test(v.normalize('NFKC'));
const newId = () => 'local-'+crypto.randomUUID();
function accepted(d) {
	if (isGame(d)) return sameValue({...d,title:autoplay.title,group:autoplay.group,rev:1,notes:{}},autoplay) &&
		validName(d.group) && validName(d.title) && Number.isSafeInteger(d.rev) && d.rev>0 &&
		d.notes?.constructor===Object && Object.entries(d.notes).every(([id,v])=>autoplay.order.includes(id) && typeof v==='string' && v.length<=80);
	return d?.schema === 1 && Object.keys(d).every(k=>own(receipt_total_line,k)) && d.uid!==foundation.uid && d.uid!==autoplay.uid && d.active===false && d.binding==='receipt-total' && d.access==='owner' && validName(d.title) && validName(d.group) &&
		typeof d.uid==='string' && /^[a-z][a-z0-9-]{0,47}$/.test(d.uid) &&
		Number.isSafeInteger(d.rev) && d.rev > 0 && d.rev < 1000000 &&
		Array.isArray(d.order) && d.order[0] === 'start' &&
		d.order.every(id => typeof id === 'string' && receiptIds.includes(id)) && new Set(d.order).size === d.order.length &&
		d.order.includes('owner') === d.order.includes('send') && ['stop','error'].includes(d.excluded) &&
		d.notes?.constructor === Object && Object.entries(d.notes).every(([id,v]) => own(steps,id) && typeof v === 'string' && v.length <= 80) &&
		d.links?.constructor === Object && Object.entries(d.links).every(([id,v]) => own(states,id) && typeof v === 'string' && (!v || own(outputs,v))) &&
		!Object.keys(problems(d)).length;
}
// Opaque, non-resolvable UI fixtures only. Never accept references from the start file.
const refs = {extract:'mock-71c3',check:'mock-ea65',render:'mock-9874',send:'mock-b4d7',verify:'mock-561a'};
function requirements(d) {
	return actionIds(d).map(id=>{
		const a = actions[states[id].ask];
		return {credentialRef:refs[id],operation:a.subject,scope:a.auth.scopes,approval:a.auth.approval,expiresAt:null};
	});
}
function projection(d) {
	if (!accepted(d)) return null;
	if (isGame(d)) return {draft:d,simulationOnly:true,active:false};
	const ids = actionIds(d);
	const flow = structuredClone(example.flow);
	flow.flow = d.uid;
	flow.rev = d.rev;
	if (d.title !== sample().title) flow.summary = d.title;
	flow.initial = ids[0];
	const chain = ids.map((id,i) => {
		const s = structuredClone(states[id]);
		if (d.notes[id]) s.summary = d.notes[id];
		s.result[success[id]] = ids[i+1] || 'done';
		if (id === 'check') s.result.excluded = d.excluded;
		const key = field(id);
		s.with[key] = d.links[id] === 'start' ? {input:key} : {ref:key};
		return s;
	});
	flow.states = chain.concat(flow.states.filter(s => s.end));
	const last = ids.at(-1);
	flow.criteria = [{id:'verified',state:last,outcome:success[last]}];
	return {draft:d, flow, accessRequirements:requirements(d), pins:Object.fromEntries(chain.map(s => [s.ask,example.pins[s.ask]])), active:false};
}
function propose(text) {
	if (!/レシート|合計|金額/.test(text)) return null;
	const d = sample();
	if (!/送信|共有|LINE|投稿/i.test(text) || /しない|しません|不要/.test(text)) {
		d.order = d.order.slice(0,4);
		d.title = 'レシートの合計を整形';
	}
	if (/AI|判断/i.test(text)) d.order.splice(3,0,'ai');
	d.uid = newId();
	d.group = '作成案';
	return accepted(d) ? d : null;
}
