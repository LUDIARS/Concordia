// Domain: ana-engine. A sheet has no destination, credentials, authority or start key.
function parseSheet(text) {
	const x=JSON.parse(text);
	const count=s=>(s.match(/"(?:[^"\\]|\\.)*"\s*:/g)||[]).length;
	const exact=(o,keys)=>o && o.constructor===Object && Object.keys(o).sort().join('|')===keys.split(' ').sort().join('|');
	if (count(text)!==count(JSON.stringify(x)) || !exact(x,'group title definition') ||
		!validName(x.group) || !validName(x.title)) throw Error('シート名・重複キー・未定義の項目を確認してください。');
	const f=x.definition;
	const extra=['outputs','once','every'].filter(k=>f?.[k]!==undefined).map(k=>' '+k).join('');
	if (!exact(f,'inputs initial states criteria'+extra) ||
		!Array.isArray(f.states) || f.states.length>64 || !f.states.length || f.states[0]?.id!==f.initial ||
		f.states[0].end || !Array.isArray(f.criteria) || f.inputs?.constructor!==Object)
		throw Error('親の定義形式と開始地点を確認してください。');
	return x;
}

async function importSheet() {
	const mine=live.projects.filter(p=>p.edit);
	if (!mine.length) return live.verified ? show('取込不可','このプロジェクトのワークフローを編集する権限が必要です。') : askToken();
	let project=mine[0].project, sheet;
	const file=el('input',{type:'file',accept:'.json,application/json','aria-label':'定義シート'});
	const status=div('soft','ファイルを選んでください。保存・起動はしません。');
	const go=btn('親で検査して編集',async()=>{
		go.disabled=true;
		try {
			const {group,title,definition}=sheet;
			const parts=await partsOf(project);
			for (const s of definition.states.filter(s=>s.ask)) {
				const a=parts.actions.find(p=>p.subject===s.ask && p.usable);
				if (!a || !s.ask.startsWith('nodes.v1.') || !a.needs['digest-a'] || !a.needs['digest-b']) throw Error('登録済みプログラムがありません。');
				const pin=s.with?.pin?.const;
				if (!/^[a-f0-9]{64}$/.test(pin) || ['a','b'].some((k,i)=>{
					const id='digest-'+k, value='h'+pin.slice(i*32,(i+1)*32);
					return s.with[id]?.const!==value || a.needs[id].values?.[0]!==value;
				})) throw Error('プログラムの版またはダイジェストが一致しません。');
			}
			const check=await call('workflows/check',{group,title,project,definition});
			if (check.problems?.length) throw Error(check.problems[0].message);
			const next=workOf({uid:'',latest:0,project},{group,title,flow:{...definition,start:{once:definition.once,every:definition.every}}});
			next.dirty=true;
			await openWork(next);
		} catch(e) {status.textContent=e.message;go.disabled=false;}
	},'main','check',{disabled:true});
	let serial=0;
	file.onchange=async()=>{
		const seq=++serial;
		go.disabled=true;
		try {
			const f=file.files[0];
			if (!f || f.size>65536) throw Error('64 KiB 以下の JSON を指定してください。');
			const x=parseSheet(new TextDecoder('utf-8',{fatal:true}).decode(await f.arrayBuffer()));
			if (seq!==serial) return;
			sheet=x;
			status.replaceChildren(el('strong',{},pathOf(x)),stepLines(x.definition),fold('入力・分岐・版を確認',false,pre(x.definition)));
			go.disabled=false;
		} catch(e) {if(seq===serial)status.textContent=e.message;}
	};
	show('定義シートを取り込む',select('対象プロジェクト',mine.map(p=>[p.project,p.project]),project,v=>{project=v;}),
		file,status,div('actions',btn('戻る',close),go));
}
function exportSheet() {
	const {group,title,definition}=bodyOf(work);
	const url=URL.createObjectURL(new Blob([JSON.stringify({group,title,definition},null,2)],{type:'application/json'}));
	el('a',{href:url,download:'workflow-sheet.json'}).click();
	setTimeout(()=>URL.revokeObjectURL(url),1000);
}
// Free text stays in this tab. Only a matching synthetic observation can complete the delegation.
function privateField(label,write) {
	const box=el('textarea',{'aria-label':label,maxlength:500,rows:3,autocomplete:'off'});
	const report=div('soft','合成文のみ。本文を送信せず、登録済みの委託結果と参照を照合します。');
	let serial=0;
	box.oninput=async()=>{
		const seq=++serial;
		write('');
		if (!box.value.trim() || !crypto.subtle) {report.textContent='参照を作成できません。';return;}
		const bytes=await crypto.subtle.digest('SHA-256',new TextEncoder().encode(box.value.trim()));
		if (seq!==serial) return;
		write('ref-'+Array.from(new Uint8Array(bytes),n=>n.toString(16).padStart(2,'0')).join(''));
		report.textContent='参照を作成済み ・ 本文は送信しません';
	};
	return el('label',{},label,box,report);
}

// This screen is available only with the isolated provider. Never send model requests here.
async function workerDirectory() {
	try {
		const data=await call('test-program-workers');
		const pretty=m=>m.provider+' / '+m.model+' ・ '+m.version;
		const boxes=Object.entries(data.children).map(([id,w])=>{
			const snap=w.snapshot;
			const age=data.now-snap.observedAt;
			const ready=snap.source===w.endpoint && snap.online && snap.query && snap.conversation && age>=0 && age<=data.maxAge;
			let enabled=w.enabled, profile=w.default;
			const save=btn('設定を保存 '+id,async()=>{
				save.disabled=true;
				try {
					await call('test-program-workers',{worker:id,revision:data.revision,enabled,default:profile});
					await workerDirectory();
				} catch (e) {failed(e);}
			},'main','check');
			return div('sheet',div('bar',el('h3',{},id),tag('soft',ready?'Nexus 接続確認済み':'Nexus 接続待ち')),
				div('soft',w.endpoint+' ・ '+age+' 秒前の合成観測'),
				el('label',{},'LLM 使用',select('LLM 使用 '+id,[['on','許可'],['off','オフ']],enabled?'on':'off',v=>{enabled=v==='on';})),
				el('label',{},'既定の要求モデル',select('既定の要求モデル '+id,w.allowed.map(k=>[k,pretty(data.profiles[k])]),profile,v=>{profile=v;})),
				pair('許可済み',w.allowed.map(k=>pretty(data.profiles[k])).join('、')),
				pair('Nexus の観測',Object.values(snap.observed).map(pretty).join('、')||'未観測'),
				div('actions',save));
		});
		show('子の設定と観測',div('soft','隔離試験 ・ 設定 v'+data.revision+' ・ 実接続やモデル起動はありません。'),boxes,btn('閉じる',close));
	} catch (e) {failed(e);}
}
