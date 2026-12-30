// Only synthetic events. A stop appends evidence without counting the step twice.
const conditions = {
	play:['Pending','hold','…','自動プレイの観測待ち','合成の証跡を確認'],
	evaluate:['接続待ち','hold','…','委託先が未設定。つながるまで先へ進まない','合成の評価を確認'],
	ok:['成功','good','✓','全工程が完了','操作なし'],
	running:['実行中','act','▶','処理中','次の結果を確認'],
	input:['入力待ち','hold','…','確定通知の入力待ち','合成入力を補う'],
	time:['時刻待ち','hold','◷','次の照合時刻まで待機','模擬時計を進める'],
	dependency:['依存待ち','hold','…','Qs の応答待ち','依存先の復帰を確認'],
	owner:['承認待ち','hold','◇','本人の判断待ち','金額と登録先を確認'],
	ai:['接続待ち','hold','…','委託先が未設定。つながるまで先へ進まない','合成の判定結果を確認'],
	model:['失敗','bad','!','委託の結果の型が不一致','型の再検証が必要'],
	error:['失敗','bad','!','照合結果が不明','受付記録を照合・再送しない'],
	denied:['中止','quiet','−','本人が却下','操作なし'],
	excluded:['中止','quiet','−','共有条件に一致しない','操作なし'],
	rejected:['失敗','bad','!','条件の不一致をエラーとして終了','定義の分岐を確認']
};
const evidence = {
	game:steps.game[3], play:'模擬プレイ受付 ・ 1件', observe:'合成観測 ・ 12操作でゴール到達 ・ 証跡 demo-trace-01',
	evaluate:'合成評価 ・ 4欄と観測を確認', report:'評価は達成。良点は経路の明瞭さ。改善点は開始時の案内。不確実性は合成1試行のみ。',
	start:'合成レシート 1,280円', extract:'確認済み合計 1,280円', check:'確定済み・私用・日本円',
	render:'1,280円', ai:'boolean → true（合成）', owner:'本人承認（模擬）', send:'受付 1 件（模擬）',
	verify:'プロバイダー受理（模擬）・到着未確認'
};
const stopAt = {running:'render',input:'start',time:'verify',dependency:'extract',owner:'owner',ai:'ai',
	model:'ai',error:'verify',excluded:'check'};
const reasons = {
	model:'boolean が必要な箇所で文字列を検出。型検査に通るまで後続へ進めません。',
	error:'conexus.message.status → uncertain（合成）。受理・到着とも未確認。自動再送なし。',
	time:'照合間隔 1 秒・最大 6 回。次回は最終更新の 1 秒後。',
	owner:'owner ・ 1,280円 → shopping-line（模擬）',
	dependency:'qs.receipt.summary.read → 未応答',input:'event : id が未入力',
	ai:'委託先が未設定。合成 boolean を待機中。',excluded:'私用の確認なし（合成）'
};
let serial = 0;
function record(r, status, text, detail) {
	r.updated = r.seed ? r.updated + 1000 : Math.max(Date.now(),r.updated);
	r.status = status;
	r.history.push({seq:r.history.length+1, at:r.updated, step:r.current, kind:status, text, detail});
}
function advance(r, scenario) {
	const order = r.definition.order;
	while (r.done < order.length) {
		r.current = order[r.done];
		let hold = scenario && stopAt[scenario] === r.current ? scenario : null;
		if (r.current === 'owner' && !r.approved) hold = 'owner';
		if (r.current==='play' && !r.observed) hold='play';
		if (r.current==='evaluate' && !r.evaluated) hold='evaluate';
		if (hold) {
			if (hold === 'excluded' && r.definition.excluded === 'error') hold = 'rejected';
			record(r,hold,conditions[hold][3],reasons[hold] || reasons[scenario]);
			return;
		}
		record(r,'ok',evidence[r.current],success[r.current]);
		r.done++;
	}
}
function simulate(d,scenario,seed=null) {
	if (!accepted(d)) throw new Error('Invalid draft');
	const started = seed?.started ?? Date.now();
	const r = {id:++serial,definition:structuredClone(d),started,updated:started,history:[],done:0,
		approved:seed?.approved ?? false, scenario, seed:!!seed};
	advance(r,scenario);
	r.seed = false;
	return r;
}
function resume(r,deny=false) {
	const prev = r.status;
	if (prev==='play') r.observed=true;
	else if (prev==='evaluate') r.evaluated=true;
	else if (prev === 'owner') {
		if (deny) return record(r,'denied','模擬承認を却下');
		r.approved = true;
	} else if (!['running','time','dependency','input','ai','model','error'].includes(prev)) return;
	if (prev === 'time') r.updated += 1000;
	record(r,'running',prev === 'error' ? '模擬受付記録を照合・再送なし' :
		prev === 'model' ? '合成 boolean を再検証' : '模擬再開',conditions[prev][4]);
	advance(r,r.scenario === prev ? null : r.scenario);
}
const aiExample = sample();
aiExample.order.splice(3,0,'ai');
aiExample.rev = 2;
const runs = ['ok','running','dependency','time','input','ai','error','owner','model'].map((k,i,all) =>
	simulate(['ai','model'].includes(k) ? aiExample : sample(), k, {
		approved:['ok','time','error'].includes(k), started:Date.now()-(all.length-i)*60000
	})).reverse();
