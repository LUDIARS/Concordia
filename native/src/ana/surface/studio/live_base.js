// Workflows of this Cc. The server owns versions, permission and runs; nothing here is kept in the browser.
let mode = cc ? 'cc' : 'sample';
const tokenKey = 'concordia-admin-token';
const live = {entries:[],projects:[],schedules:false,verified:false,parts:{},runs:[],decisions:[],flows:[],allRuns:[],detail:null,problems:[],notices:[],error:'',ready:false};
let work = null, picked = 'start', shownRun = null, checking = 0;
const enc = encodeURIComponent;
function token(value) {
	try {
		if (value===undefined) return sessionStorage.getItem(tokenKey) || '';
		value ? sessionStorage.setItem(tokenKey,value) : sessionStorage.removeItem(tokenKey);
	} catch { return ''; }
}
async function call(path,body) {
	const headers = {};
	if (token()) headers['x-concordia-admin-token'] = token();
	if (body) headers['content-type'] = 'application/json';
	const reply = await fetch('/v1/ana/'+path,{method:body?'POST':'GET',headers,body:body && JSON.stringify(body),cache:'no-store'});
	const data = await reply.json().catch(()=>({}));
	if (!reply.ok) throw Object.assign(new Error(data.message || 'サーバーが答えませんでした（'+reply.status+'）'),{code:data.error,problems:data.problems || []});
	return data;
}
function failed(error) {
	if (error.code==='identity_required') return askToken();
	show('できませんでした',div('issue',error.message),error.problems?.length>0 && el('ul',{},error.problems.map(p=>el('li',{},where(p),p.message))));
}
function askToken() {
	const box = el('input',{type:'password','aria-label':'管理トークン',autocomplete:'off'});
	const issue = div('issue');
	const go = async ()=>{
		token(box.value.trim());
		await refresh();
		if (live.verified) {close(); draw();} else {token(''); issue.textContent = 'このトークンでは本人と確かめられませんでした。';}
	};
	box.onkeydown = e=>{if (e.key==='Enter') go();};
	show('本人の確認',div('soft','変える・始める・答えるには、本人の確認が要ります。このタブを閉じるまで覚えます。'),el('label',{},'管理トークン',box),issue,
		div('actions',btn('キャンセル',close),btn('確認する',go,'main')));
}
async function refresh() {
	try {
		const [list,runs,decisions,kept] = await Promise.all([call('workflows'),call('runs?limit=100'),call('decisions'),call('flows')]);
		Object.assign(live,{entries:list.workflows,projects:list.projects,schedules:list.schedules,verified:list.viewer.verified,runs:runs.runs.filter(r=>r.flow.startsWith('wf-')),decisions:decisions.decisions,flows:kept.flows.filter(f=>!list.workflows.some(w=>w.uid===f.flow)),allRuns:runs.runs,error:'',ready:true});
		live.detail = shownRun ? await call('runs/'+enc(shownRun)) : null;
	} catch (error) { live.error = error.message; }
}
async function partsOf(project) {
	live.parts[project] ??= await call('workflows/parts?project='+enc(project));
	return live.parts[project];
}
const mayEdit = project => live.projects.some(p=>p.project===project && p.edit);
const operates = project => live.projects.some(p=>p.project===project && p.operate);
// A part that wants its own digest as input. The author never types it, so the screen shows it as one fixed version.
const pinned = part => Boolean(part?.needs.pin && part.needs['digest-a'] && part.needs['digest-b']);
const delegated = part => Boolean(part?.summary.includes(' delegation / '));	// until a declaration can say so itself
const partOf = step => step.ask ? live.parts[work.project]?.actions.find(a=>a.subject===step.ask) : null;

// A draft keeps the states as they are saved, so that nothing the screen does not show is lost.
// '@next' stands for the following step, or the completed end after the last one.
const ends = [['done','完了','completed'],['stopped','中止','cancelled'],['failed','失敗','failed'],['late','期限切れ','timed_out']];
const freshId = ()=>'s-'+crypto.randomUUID().slice(0,8);
const personStep = role => ({id:freshId(),summary:'人が確かめる',decision:{role,command:'この内容で進めてよい',reason:'人が確かめてから進める',expiresMs:86400000},result:{approved:'@next',denied:'stopped',expired:'late'}});
// The declaration does not say which outcome is the good one. Guess by name; the author sees and changes it.
const goodNames = /^(ready|ok|done|succeeded|eligible|published|exact|formatted|accepted|recorded|registered|sent|valid|finished|answered)$/;
function serviceStep(part,role,preset) {
	const good = part.outcomes.find(o=>goodNames.test(o.name)) || part.outcomes[0];
	const result = {failed:'failed',cancelled:'stopped',timed_out:'failed'};
	for (const o of part.outcomes) result[o.name] = o===good ? '@next' : 'failed';
	const step = {id:freshId(),summary:part.summary.slice(0,80),ask:part.subject,version:part.version,with:{},result};
	if (preset) {step.summary = preset.name.slice(0,80); step.with = Object.fromEntries(Object.entries(preset.with).map(([k,v])=>[k,{const:v}]));}
	if (part.confirm) needDecision(step,part.role || role);
	return step;
}
function needDecision(step,role) {
	step.decision = {role,command:step.summary,reason:'頼む前に人が確かめる',expiresMs:86400000};
	Object.assign(step.result,{denied:'stopped',expired:'late'});
}
const emptyWork = (project,role)=>({project,uid:'',baseRev:0,group:'作成中',title:'新しいワークフロー',inputs:[{name:'target',type:'id'}],texts:{},outputs:[],steps:[personStep(role)],ends:ends.map(([id,summary,end])=>({id,summary,end})),criteria:[]});
function definitionOf(d) {
	const used = new Set();
	const steps = d.steps.map((step,i)=>{
		const next = d.steps[i+1]?.id || d.ends.find(e=>e.end==='completed').id;
		const result = Object.fromEntries(Object.entries(step.result).map(([k,to])=>[k,to==='@next'?next:to]));
		Object.values(result).forEach(to=>used.add(to));
		return {...step,result};
	});
	const out = {inputs:Object.fromEntries(d.inputs.map(({name,...f})=>[name,{required:true,...f}])),initial:d.steps[0]?.id || 'done',
		states:steps.concat(d.ends.filter(e=>used.has(e.id))),criteria:d.criteria.filter(c=>d.steps.some(s=>s.id===c.state))};
	const words = steps.flatMap(s=>Object.values(s.with||{})).map(b=>b.text).filter(Boolean);
	if (words.length) out.texts = Object.fromEntries(words.map(name=>[name,d.texts[name]]));
	if (d.once) out.once = d.once;
	if (d.every) out.every = d.every;
	if (d.outputs.length) out.outputs = Object.fromEntries(d.outputs.map(({name,...o})=>[name,typedOutput(o)]));
	return out;
}
function workOf(entry,version) {
	const flow = version.flow;
	const steps = structuredClone(flow.states.filter(s=>!s.end));
	const saved = structuredClone(flow.states.filter(s=>s.end));
	const first = steps.findIndex(s=>s.id===flow.initial);
	if (first>0) steps.unshift(...steps.splice(first,1));
	const done = saved.find(e=>e.end==='completed')?.id;
	steps.forEach((s,i)=>{
		for (const [k,to] of Object.entries(s.result)) if (to===(steps[i+1]?.id || done)) s.result[k] = '@next';
	});
	const spare = ends.filter(([id,,end])=>!saved.some(e=>e.end===end || e.id===id)).map(([id,summary,end])=>({id,summary,end}));
	return {project:entry.project,uid:entry.uid,baseRev:entry.latest,group:version.group,title:version.title,once:flow.start.once,every:flow.start.every,
		outputs:Object.entries(flow.outputs||{}).map(([name,o])=>({name,...o})),
		texts:{...flow.texts},inputs:Object.entries(flow.inputs).map(([name,f])=>({name,...f})),steps,ends:saved.concat(spare),criteria:flow.criteria};
}
const bodyOf = d => ({project:d.project,group:d.group.normalize('NFKC').trim(),title:d.title.normalize('NFKC').trim(),definition:definitionOf(d),...(d.uid && {uid:d.uid,baseRev:d.baseRev})});

// A step that can come back to itself needs a limit of its own.
function looping(d) {
	const to = Object.fromEntries(definitionOf(d).states.map(s=>[s.id,Object.values(s.result||{})]));
	return d.steps.filter(s=>{
		const seen = new Set(), queue = [...to[s.id]];
		while (queue.length) {
			const id = queue.pop();
			if (id===s.id) return true;
			if (!seen.has(id) && to[id]) {seen.add(id); queue.push(...to[id]);}
		}
		return false;
	});
}
const stepOf = path => /^flow\.([a-z][a-z0-9-]*)/.exec(path)?.[1];
function where(problem) {
	const at = work?.steps.findIndex(s=>s.id===stepOf(problem.path)) ?? -1;
	return at<0 ? '' : tag('soft','ステップ '+numbered(at+1)+'：');
}
async function recheck() {
	const mine = ++checking;
	if (!work || !mayEdit(work.project)) return;
	const names = work.inputs.map(f=>f.name);
	try {
		if (new Set(names).size<names.length) throw new Error('はじめに入れる値の名前が重なっています');
		const found = await call('workflows/check',bodyOf(work));
		if (mine!==checking) return;
		live.problems = found.problems;
		live.notices = found.notices;
	} catch (error) {
		if (mine!==checking) return;
		live.problems = error.problems?.length ? error.problems : [{path:'',message:error.message}];
		live.notices = [];
	}
	if (!typing()) draw();
}
// Do not redraw under an open dialog or while Japanese input is being composed.
let composing = false;
root.addEventListener('compositionstart',()=>{composing=true;});
root.addEventListener('compositionend',()=>{composing=false;});
const typing = ()=>dialog.open || composing;
let waiting = 0;
function changed(redraw=true) {
	for (const s of looping(work)) if (!(s.maxVisits>1)) s.maxVisits = 3;
	work.dirty = true;
	clearTimeout(waiting);
	waiting = setTimeout(recheck,400);
	if (redraw) draw();
}
