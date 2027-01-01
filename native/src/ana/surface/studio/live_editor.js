// Editor of one workflow of this Cc.
const typeNames = {id:'名前・番号',positive:'1 以上の数',uint:'0 以上の数',bool:'はい・いいえ',commit:'コミット',hash:'SHA-256',time:'時刻',enum:'選択肢',entity:'対象',artifact:'成果物',text:'文'};
const keyNames = {approved:'許可',denied:'拒否',expired:'答えの期限切れ',failed:'失敗',cancelled:'取消',timed_out:'時間切れ',finished:'終了','job-failed':'動いて失敗','launch-refused':'起動を断られた','not-allowed':'登録の範囲の外','not-started':'起動の前に終わった','start-not-seen':'始まったと分からない','stopped-elsewhere':'ほかで止められた',answered:'返事が来た','not-received':'受け取られなかった','no-reply':'返事が無い','task-failed':'できなかったと返った','previous-too-long':'前の返事が長くて渡せない'};
const agentAsk = 'agent-task.request';	// the one part that takes words and waits for an outside agent
const canInput = ['id','positive','uint','bool','commit','hash'];
const stepLook = (s,ending) => ending ? ['check','standard','終わり'] : !s ? ['bolt','standard','はじめ'] : !s.ask ? ['person','owner','人の判断'] : pinned(partOf(s)) ? (delegated(partOf(s)) ? ['spark','ai','AI判断 ・ 委託'] : s.decision ? ['person','owner','人間承認'] : ['receipt','standard','プログラム']) : partOf(s)?.writes ? ['send','send','仕事を頼む'] : ['receipt','standard','読み取り'];
const look = (pic,cls,text)=>tag('type '+cls,icon(pic),text);
const same = (give,need)=>give.type===need.type || (give.type==='positive' && need.type==='uint');

function choices(step,need) {
	const out = work.inputs.filter(f=>same(f,need)).map(f=>['input:'+f.name,'はじめの値 ・ '+f.name]);
	const seen = new Set();
	for (const other of work.steps) {
		if (other===step) break;
		for (const o of partOf(other)?.outcomes || []) for (const [name,f] of Object.entries(o.gives)) {
			if (same(f,need) && !seen.has(name)) {seen.add(name); out.push(['ref:'+name,other.summary+' ・ '+name]);}
		}
	}
	if (need.type==='id') out.push(['const:','決まった値を入れる']);
	if (need.type==='enum') out.push(...need.values.map(v=>['const:'+v,v]));
	return out;
}
//頼みの文は定義の中に置き、段は名前で指す。読める長さと字は、台帳の検査がこの段の注意として返す
function wordsRow(step,name) {
	const box = el('textarea',{'aria-label':'頼みの文',rows:6,maxlength:8000,autocomplete:'off'});
	box.value = work.texts[step.with[name]?.text] || '';
	box.oninput = ()=>{
		if (box.value.trim()) {step.with[name]={text:step.id}; work.texts[step.id]=box.value;} else delete step.with[name];
		changed(false);
	};
	return el('label',{},'頼みの文',box);
}
//段が選んだ登録
const jobOf = step => live.parts[work.project]?.presets[step.ask]?.find(p=>Object.entries(p.with).every(([k,v])=>step.with[k]?.const===undefined || step.with[k].const===v));
const jobInputs = ['task','item','previous'];
function bindingRow(step,name,need) {
	const now = step.with[name];
	const job = jobOf(step);
	if (job && jobInputs.includes(name) && !now && !job.inputs.includes(name)) return null;	//この登録は受けない
	if (need.type==='text') return wordsRow(step,name);
	if (pinned(partOf(step)) && ['pin','digest-a','digest-b'].includes(name))
		return name==='pin'?fold('固定版と入出力',false,pre({subject:step.ask,pin:now?.const,needs:partOf(step)?.needs,outcomes:partOf(step)?.outcomes})):null;
	const kindOf = now && Object.keys(now)[0];
	const fixed = kindOf==='const' && need.type==='id';
	const value = !now ? '' : fixed ? 'const:' : kindOf+':'+now[kindOf];
	const requestLabels={assigned:'割当先',alternate:'明示委託先',profile:'要求モデル','requested-provider':'指定プロバイダー',effort:'実行設定'};
	const jobLabels={item:'対象',previous:'前の答え'};
	const agentLabels={agent:'頼む相手',item:'対象',previous:'前の返事'};
	const label = ((pinned(partOf(step)) && requestLabels[name])||(live.parts[work.project]?.presets[step.ask] && jobLabels[name])||(step.ask===agentAsk && agentLabels[name])||name)+' ／ '+(typeNames[need.type]||need.type)+(need.required===false?'（省ける）':'');
	return el('label',{},label,select(label,[['','未接続'],...choices(step,need)],value,v=>{
		const [source,...rest] = v.split(':');
		if (!v) delete step.with[name]; else step.with[name] = {[source]:rest.join(':')};
		changed();
	}),fixed && input('決まった値 '+name,now.const,96,v=>{step.with[name]={const:v}; changed(false);}));
}
function targetRow(step,key) {
	const at = work.steps.indexOf(step);
	const options = [['@next',at===work.steps.length-1?'完了する':'次のステップへ'],
		...work.steps.map((s,i)=>[s.id,(i<=at?'戻る：':'進む：')+numbered(i+1)+' '+s.summary]),
		...work.ends.filter(e=>e.end!=='completed').map(e=>[e.id,e.summary+'で終える'])];
	const part = partOf(step);
	const again = step.repoll?.on.includes(key);
	if (part && !part.writes && part.outcomes.some(o=>o.name===key)) options.push(['@again','間を空けて読み直す']);
	const why = Boolean(part?.errors.includes(key));
	if (why) options.push(['@same','「失敗」と同じ']);
	const label = (why?'失敗のうち「'+(keyNames[key]||key)+'」':keyNames[key]||key)+'のとき';
	return [el('label',{},label,select(label,options,again?'@again':step.result[key],v=>{
		const on = (step.repoll?.on||[]).filter(k=>k!==key);
		if (v==='@same') delete step.result[key];
		else if (v==='@again') {on.push(key); step.result[key]='failed';} else step.result[key]=v;
		if (on.length) step.repoll = {everyMs:60000,maxRounds:10,exceeded:'waiting-person',reason:'waiting',...step.repoll,on}; else delete step.repoll;
		changed();
	}))];
}
//失敗のわけのうち、まだ「失敗」とまとめて進む物
function splitRow(step) {
	const left = (partOf(step)?.errors||[]).filter(k=>!step.result[k]);
	return left.length>0 && el('label',{},'失敗のわけで分ける',select('失敗のわけで分ける',[['','分けない'],...left.map(k=>[k,keyNames[k]||k])],'',k=>{
		if (k) step.result[k]=step.result.failed;
		changed();
	}));
}
const number = (label,value,min,max,update)=>{
	const node = el('input',{type:'number','aria-label':label,value,min,max,step:1});
	node.onchange = ()=>{const n=Math.round(Number(node.value)); node.value=Number.isFinite(n)?Math.min(max,Math.max(min,n)):value; update(Number(node.value));};
	return el('label',{},label,node);
};
function waits(now) {
	const known = {3600000:'1 時間',86400000:'1 日',604800000:'7 日',2592000000:'30 日'};
	return Object.entries({[now]:Math.round(now/3600000)+' 時間',...known});
}
function decisionPart(step) {
	const d = step.decision;
	const roles = live.parts[work.project]?.roles || [];
	const text = (label,key)=>el('label',{},label,input(label,d[key],80,v=>{d[key]=v; changed(false);}));
	return [el('label',{},'答える役割',select('答える役割',Array.from(new Set([...roles,d.role]),r=>[r,r]),d.role,v=>{d.role=v; changed();})),
		text('人に出す操作','command'),text('確かめる理由','reason'),
		el('label',{},'答えの期限',select('答えの期限',waits(d.expiresMs),String(d.expiresMs),v=>{d.expiresMs=Number(v); changed();}))];
}
function inputsPart() {
	return [work.inputs.map((f,i)=>div('field',input('値の名前 '+(i+1),f.name,48,v=>{
		for (const s of work.steps) for (const b of Object.values(s.with||{})) if (b.input===f.name) b.input=v;
		f.name=v;
		changed(false);
	}),select('値の種類 '+(i+1),(canInput.includes(f.type)?canInput:[f.type,...canInput]).map(t=>[t,typeNames[t]]),f.type,v=>{f.type=v; changed();}),
		btn('',()=>{work.inputs.splice(i,1); changed();},'ghost','close',{'aria-label':f.name+' を外す'}))),
	btn('値を足す',()=>{
		let n = work.inputs.length+1;
		while (work.inputs.some(f=>f.name==='value-'+n)) n++;
		work.inputs.push({name:'value-'+n,type:'id'});
		changed();
	},'ghost','add'),div('soft','名前は、小文字の英字で始まる英数字と「-」。始める人が、始めるときに値を入れます。'),
	el('label',{class:'checkline'},(()=>{const box=el('input',{type:'checkbox',checked:work.once==='entity'}); box.onchange=()=>{work.once=box.checked?'entity':undefined; changed();}; return box;})(),'同じ対象では、同時に 1 件だけ動かす')];
}
function moveStep(step,delta) {
	const at = work.steps.indexOf(step);
	work.steps.splice(at,1);
	work.steps.splice(at+delta,0,step);
	changed();
}
function removeStep(step) {
	const at = work.steps.indexOf(step);
	work.steps.splice(at,1);
	for (const s of work.steps) for (const k of Object.keys(s.result)) if (s.result[k]===step.id) s.result[k]='@next';
	picked = work.steps[Math.max(0,at-1)]?.id || 'start';
	changed();
}
function openStep(id) {unfolded=true; picked=id; draw(); const t=document.querySelector('.mine'); t.focus({preventScroll:true}); t.scrollIntoView({block:narrow.matches?'start':'nearest'});}
function closeStep() {unfolded=false; draw(); document.querySelector('.mine').focus({preventScroll:true});}
async function addStep(at) {
	try {
		const parts = await partsOf(work.project);
		const role = parts.roles.find(r=>r!=='operator') || parts.roles[0] || 'operator';
		const put = step=>{close(); work.steps.splice(at,0,step); picked=step.id; unfolded=true; changed();};
		show('ステップを追加',btn([tag('tile owner',icon('person')),div('grow',look('person','owner','人の判断'),'人が確かめる',div('soft','許可・拒否で進み方を分ける')),icon('add')],()=>put(personStep(role)),'choice'),
			parts.actions.flatMap(a=>{
				const row = (name,detail,preset)=>btn([tag('tile '+(a.writes?'send':'standard'),icon(a.writes?'send':'receipt')),div('grow',a.writes?look('send','send','仕事を頼む'):look('receipt','standard','読み取り'),name,div('soft',detail+(a.usable?'':' ・ '+a.why))),icon('add')],()=>put(serviceStep(a,role,preset)),'choice');
				if (!parts.presets[a.subject]) return [row(a.summary,a.service)];
				if (!parts.presets[a.subject].length) return [div('soft section',a.summary+'：登録した仕事がまだありません。')];
				return parts.presets[a.subject].map(p=>row(p.name,[p.with.service,p.with.operation,p.with.profile,p.with.target].join(' ・ '),p));
			}),!parts.actions.length && div('soft','つながっているサービスはまだありません。'));
	} catch (error) { failed(error); }
}
//登録した仕事を選んだ段は、値が全部決まっている。開いて見せるのは、読みたいときだけ
const registeredJob = (step,part) => Boolean(part && live.parts[work.project].presets[part.subject] && !issuesOf(step.id).length);
const takesWords = step => Boolean(jobOf(step)?.inputs.includes('task'));
const jobText = step => ['service','operation','profile','target'].map(k=>step.with[k]?.const).filter(Boolean).join(' ・ ');
const issuesOf = id => [...live.problems,...live.notices].filter(p=>p.path.startsWith('flow.outputs')?id==='end':id==='start'?!work.steps.some(s=>s.id===stepOf(p.path)):stepOf(p.path)===id);
// A redraw keeps what the author has opened or closed.
const folds = new Map();
function section(name,open,...kids) {
	const key = picked+'/'+name;
	const node = fold(name,folds.get(key) ?? open,...kids);
	node.ontoggle = ()=>folds.set(key,node.open);
	return node;
}
function stepDetail() {
	const step = work.steps.find(s=>s.id===picked);
	const ending = picked==='end';
	const at = ending ? work.steps.length : work.steps.indexOf(step);
	const [pic,cls,text] = stepLook(step,ending);
	const part = step && partOf(step);
	const loop = step && looping(work).includes(step);
	return el('aside',{class:'sheet detail',tabindex:-1},
		div('bar',tag('eyebrow','ステップ '+numbered(at+1)),btn('たたむ',closeStep,'mobile ghost','up')),
		div('inline section',tag('tile '+cls,icon(pic)),div('',look(pic,cls,text),el('h3',{},step?.summary || (ending?'返す値を決める':'人が始める')))),
		issuesOf(picked).map(p=>div('issue',p.message)),
		!step && !ending && [section('はじめに入れる値',true,inputsPart()),section('周期',Boolean(work.every),everyPart())],
		ending && section('終わったときに返す値',true,outputsPart()),
		step?.ask && part && step.version!==part.version && btn('つながっている版（'+part.version+'）に替える',()=>{step.version=part.version; changed();},'','check'),
		step && el('label',{},'要約',input('要約',step.summary,80,v=>{step.summary=v; changed(false);})),
		step?.ask && section('渡す値',!registeredJob(step,part) || takesWords(step),pair('頼む先',(part?.service||'つながっていない')+' ・ '+step.ask),part && !part.usable && div('issue',part.why),
			part ? Object.entries(part.needs).sort(([,a],[,b])=>(b.type==='text')-(a.type==='text')).map(([name,need])=>bindingRow(step,name,need)) : null),
		step?.decision && section(step.ask?'頼む前の人の確認':'人の判断',true,decisionPart(step)),
		step?.ask && !part?.confirm && btn(step.decision?'人の確認を外す':'頼む前に人が確かめる',()=>{
			if (step.decision) {delete step.decision; delete step.result.denied; delete step.result.expired;}
			else needDecision(step,live.parts[work.project]?.roles[0] || 'operator');
			changed();
		},'ghost','person'),
		step && section('結果ごとの進み方',true,Object.keys(step.result).map(k=>targetRow(step,k)),splitRow(step),
			step.repoll && [number('読み直す間（秒）',step.repoll.everyMs/1000,1,86400,v=>{step.repoll.everyMs=v*1000; changed();}),number('読み直す回数',step.repoll.maxRounds,1,1000,v=>{step.repoll.maxRounds=v; changed();})],
			loop && number('このステップに入れる回数の上限',step.maxVisits||3,2,1000,v=>{step.maxVisits=v; changed();})),
		step && section('技術詳細',false,pre(definitionOf(work).states[at])),
		step && div('bar tools',div('inline',btn('上へ',()=>moveStep(step,-1),'','up',{disabled:at===0}),btn('下へ',()=>moveStep(step,1),'','down',{disabled:at===work.steps.length-1})),
			btn('削除',()=>removeStep(step),'ghost danger','',{disabled:work.steps.length===1})));
}
function stepCard(step,i) {
	const id = step?.id || 'start';
	const [pic,cls,text] = stepLook(step);
	const issue = issuesOf(id)[0];
	const active = id===picked, open = active && unfolded;
	const back = step ? Object.entries(step.result).filter(([,to])=>work.steps.findIndex(s=>s.id===to)>=0 && work.steps.findIndex(s=>s.id===to)<=i-1) : [];
	const soft = !step ? work.inputs.map(f=>f.name).join('・') || '入れる値なし' : step.ask ? (registeredJob(step,partOf(step)) && jobText(step)) || step.ask : step.decision.role+' が答える';
	return [btn([tag('number',numbered(i)),tag('tile '+cls,icon(pic)),div('grow',look(pic,cls,text),el('strong',{},step?.summary || '人が始める'),div(issue?'issue':'soft',issue?.message || soft)),
		icon(!narrow.matches?'right':open?'up':'down')],()=>narrow.matches && open?closeStep():openStep(id),'sheet card '+(active?'mine ':'')+(issue?'invalid':''),'',{'aria-current':active?'step':null,'data-step':id}),
		narrow.matches && open && stepDetail(),
		div('gap',btn('',()=>addStep(i),'plus','add',{'aria-label':(step?.summary||'はじめ')+'の後に追加'}),
			back.length>0 && tag('branch',back.map(([k,to])=>(keyNames[k]||k)+' → '+numbered(work.steps.findIndex(s=>s.id===to)+1)+' に戻る').join(' ・ ')))];
}
function liveEditor() {
	if (!work) return div('wrap narrow',div('bar',el('h1',{},'エディター'),btn('新規作成',createWork,'main','add')),div('sheet','新しく作るか、ワークフロー一覧から開いてください。'));
	const entry = live.entries.find(e=>e.uid===work.uid);
	const n = live.problems.length;
	return div('wrap',div('bar heading',div('inline',el('h1',{},tag('group',work.group+'/'),work.title),btn('名前を変更',renameWork,'ghost small'),
			tag('pill',work.project),tag('pill',work.uid?'v'+work.baseRev+(work.dirty?' を編集中':''):'未保存'),entry?.active>0 && tag('pill','動かせる版 v'+entry.active)),
			!mayEdit(work.project)?tag('soft','見るだけの状態'):n?tag('issue',n+' 件の直す所'):live.notices.length?tag('issue','登録に無い仕事がある'):tag('valid',icon('check'),'今の接続で動かせる')),
		div('grid',div('column',div('bar',title('ワークフロー'),tag('soft',work.steps.length+' ステップ')),stepCard(null,0),work.steps.map((s,i)=>stepCard(s,i+1)),endCard()),
			!narrow.matches && stepDetail()));
}
