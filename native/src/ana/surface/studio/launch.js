// A closed, single-instance schema. Never pass values read from a file to a service.
function startSchema(d) {
	return {
		$schema:'https://json-schema.org/draft/2020-12/schema',
		const:{
			schema:'cc.studio.start.v1',rev:d.rev,
			request:{project:'p1',flow:d.uid,startKey:'synthetic-'+d.uid+'-'+d.rev,
				entity:isGame(d)?'demo-game':'receipt-1280',inputs:isGame(d)?autoplay.inputs:{event:'synthetic-1280'},title:isGame(d)?'合成プレイ':'合成レシート 1,280円'}
		}
	};
}
function sameValue(value,expected) {
	if (!expected || typeof expected !== 'object') return value===expected;
	return value && typeof value==='object' && Array.isArray(value)===Array.isArray(expected) &&
		Object.keys(value).length===Object.keys(expected).length &&
		Object.entries(expected).every(([k,v])=>own(value,k) && sameValue(value[k],v));
}
async function validates(file,schema) {
	if (!file || file.size>4096) return false;
	try {
		const text = new TextDecoder('utf-8',{fatal:true}).decode(await file.arrayBuffer());
		const parsed = JSON.parse(text);
		// None of the allowed strings contain colons. Reject duplicate keys lost by JSON.parse.
		const separators = s => s.split(':').length;
		return sameValue(parsed,schema.const) && separators(text)===separators(JSON.stringify(schema.const));
	} catch { return false; }
}
function downloadExample(data) {
	const url = URL.createObjectURL(new Blob([JSON.stringify(data,null,2)],{type:'application/json'}));
	el('a',{href:url,download:'synthetic-start.json'}).click();
	setTimeout(()=>URL.revokeObjectURL(url),1000);
}
function fromFile(d) {
	const schema = startSchema(d);
	const picker = el('input',{type:'file',accept:'.json,application/json','aria-label':'起動ファイル'});
	const error = div('issue');
	picker.onchange = async ()=>{
		const file = picker.files[0];
		error.textContent = "";
		if (!file) return;
		const valid = await validates(file,schema);
		if (!picker.isConnected || !dialog.open || picker.files[0]!==file) return;
		if (!valid) {
			picker.value = '';
			error.textContent = '検査失敗。形式・対象・版・入力を確認してください。起動していません。';
			return;
		}
		confirmStart(d,schema.const.request);
	};
	show('ファイル起動（模擬）',el('strong',{},pathOf(d)+' ・ v'+d.rev),
		div('soft','この定義の JSON 1件のみ ・ 最大 4 KiB'),
		btn('合成ファイルを保存',()=>downloadExample(schema.const),'choice','save'),
		el('label',{},'ファイルを選んで検査',picker),error,fold('JSON Schema',false,pre(schema)));
}
function confirmStart(d,request) {
	const confirm = el('input',{type:'checkbox'});
	const start = btn('1件を模擬起動',()=>{
		if (!confirm.checked) return;
		close();
		let r = runs.find(item=>item.startKey===request.startKey);
		if (!r) {
			r = simulate(d,'ok');
			r.startKey = request.startKey;
			runs.unshift(r);
		}
		opened = r.id;
		navigate('実行一覧');
		document.querySelector('[data-run="'+r.id+'"]').scrollIntoView({block:'start'});
	},'main','play',{disabled:true});
	confirm.onchange = ()=>{start.disabled=!confirm.checked;};
	show('起動内容の確認',tag('valid',icon('check'),'検査済み ・ 未起動'),
		el('h3',{},pathOf(d)+' ・ v'+d.rev),pair('定義 ID',d.uid),pair('入力',isGame(d)?steps.game[3]:'synthetic-1280 ・ id ・ 1,280円'),
		pair('必要な権限',isGame(d)?'p1 の operator（模擬）':'本人限定 ・ p1 の operator（模擬）'),
		div('notice',isGame(d)?'Ingenium 未接続 ・ 合成結果のみ':'原本はイベント専用です。実 API の手動起動は不可。同じ開始キーはこのタブの履歴を開きます。'),
		permissionDetails(d),fold('POST /v1/ana/runs の形式',false,pre(request)),
		el('label',{class:'checkline'},confirm,'版・入力と必要な権限を確認しました'),
		div('actions',btn('キャンセル',close),start));
}
function inspectRun(r) {
	const status = ({ok:'completed',owner:'waiting_person',denied:'cancelled',excluded:'cancelled',
		rejected:'failed',model:'blocked',error:'blocked',dependency:'blocked',input:'blocked'})[r.status] || 'running';
	const terminal = ['completed','failed','cancelled','timed_out'].includes(status);
	const id = 'mock-'+r.id;
	const run = {id,flow:r.definition.uid,flowRev:r.definition.rev,status,state:r.current};
	show('状態照会（模擬）',el('h3',{},pathOf(r.definition)),
		pair('実行 ID',id),pair('状態',(terminal?status==='completed'?'完了':'終了':'Pending')+' ・ '+status),
		pair('現在',nameOf(r.current)),pair('根拠',r.history.at(-1).text),
		fold('GET /v1/ana/runs/'+id,false,pre({run,history:r.history})),
		div('soft','このタブ内の合成履歴。照会による再実行・送信なし。'));
}
