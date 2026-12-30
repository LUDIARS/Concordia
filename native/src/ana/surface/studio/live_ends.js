// What a workflow of this Cc takes on a schedule and gives back when it completes.
function gives() {
	const out = work.inputs.map(f=>({key:'input:'+f.name,label:'はじめの値 ・ '+f.name,field:{type:f.type,...(f.values && {values:f.values}),...(f.of && {of:f.of})}}));
	for (const step of work.steps) for (const o of partOf(step)?.outcomes || []) for (const [name,f] of Object.entries(o.gives)) {
		if (!out.some(s=>s.key==='ref:'+name)) out.push({key:'ref:'+name,label:step.summary+' ・ '+name,field:{type:f.type,...(f.values && {values:f.values}),...(f.of && {of:f.of})}});
	}
	return out;
}
const sourceKey = o => o.from ? Object.entries(o.from)[0].join(':') : '';
// The type follows its source. A source this Cc no longer knows keeps the type it was saved with.
function typedOutput(o) {
	const found = gives().find(s=>s.key===sourceKey(o));
	return found ? {required:o.required!==false,from:o.from,...found.field} : {required:true,type:'id',...o};
}
const freeName = (list,base) => { let n = 1; while (list.some(x=>x.name===base+'-'+n)) n++; return base+'-'+n; };
function outputsPart() {
	const all = gives();
	return [work.outputs.map((o,i)=>div('field',input('返す値の名前 '+(i+1),o.name,48,v=>{o.name=v; changed(false);}),
		select('返す値の元 '+(i+1),[['','選ぶ'],...all.map(s=>[s.key,s.label])],sourceKey(o),v=>{const [kind,...rest]=v.split(':'); if (v) o.from={[kind]:rest.join(':')}; changed();}),
		btn('',()=>{work.outputs.splice(i,1); changed();},'ghost','close',{'aria-label':o.name+' を外す'}),
		el('label',{class:'checkline'},checkbox(o.required!==false,v=>{o.required=v; changed();}),'必ず返す'))),
	btn('値を足す',()=>{const s=all[0]; if (!s) return; const [kind,...rest]=s.key.split(':'); work.outputs.push({name:freeName(work.outputs,'result'),from:{[kind]:rest.join(':')},required:true}); changed();},'ghost','add',{disabled:!all.length}),
	div('soft','型は元の値から決まります。「必ず返す」値は、完了するどの道でも揃わないと動かせません。')];
}
function checkbox(checked,update) {
	const box = el('input',{type:'checkbox',checked});
	box.onchange = ()=>update(box.checked);
	return box;
}
function everyPart() {
	const every = work.every;
	return [el('label',{class:'checkline'},checkbox(Boolean(every),v=>{work.every = v ? {ms:3600000,inputs:{}} : undefined; changed();}),'決まった間隔でも始める'),
		every && [number('間隔（分）',every.ms/60000,1,44640,v=>{every.ms=v*60000; changed();}),
			work.inputs.map(f=>el('label',{},'毎回入れる '+f.name,f.type==='bool' ? select('毎回入れる '+f.name,[['','選ぶ'],['false','いいえ'],['true','はい']],String(every.inputs[f.name]??''),v=>{if (v) every.inputs[f.name]=v==='true'; else delete every.inputs[f.name]; changed();}) :
				input('毎回入れる '+f.name,String(every.inputs[f.name]??''),128,v=>{if (v.trim()) every.inputs[f.name]=['positive','uint'].includes(f.type)?Number(v):v.trim(); else delete every.inputs[f.name]; changed(false);}))),
			div('soft','前の回が終わっていなければ、次の回は飛ばします。')],
		!live.schedules && div('soft','この Cc では、周期で始めることをまだ開いていません。保存はできますが、動かせる版にはできません。')];
}
function endCard() {
	const active = picked==='end', issue = issuesOf('end')[0];
	return [btn([tag('tile standard',icon('check')),div('grow',el('strong',{},'完了'),div(issue?'issue':'soft',issue?.message || (work.outputs.length?work.outputs.map(o=>o.name).join('・')+' を返す':'返す値なし'))),
		icon(!narrow.matches?'right':active && unfolded?'up':'down')],()=>narrow.matches && active && unfolded?closeStep():openStep('end'),'sheet card '+(active?'mine ':'')+(issue?'invalid':''),'',{'aria-current':active?'step':null,'data-step':'end'}),
		narrow.matches && active && unfolded && stepDetail()];
}
