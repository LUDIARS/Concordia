(() => {
  const el = id => document.getElementById(id);
  const label = {ready:'接続済み',unknown:'未確認',timeout:'タイムアウト',denied:'認証拒否',
    refused:'接続拒否',sync:'照合中',invalid:'応答不一致',checking:'検査中',unavailable:'利用不可'};
  let csrf, version, admin = false, busy = false;
  function lock(value) {
    busy = value;
    el('reload').disabled = value;
    for (const id of ['service','profile','check','save']) el(id).disabled = value || !admin;
  }
  async function refresh() {
    const r = await fetch('status');
    if (!r.ok) throw Error();
    const data = await r.json();
    csrf = r.headers.get('X-CSRF');
    version = r.headers.get('ETag');
    admin = data.role === 'admin';
    el('role').textContent = admin ? 'ローカル管理者' : '閲覧者　·　変更不可';
    const stale = !data.observed || Math.abs(Date.now()/1000-data.observed)>30;
    el('stamp').textContent = data.observed ? '最終観測 ' + new Date(data.observed*1000).toLocaleString('ja-JP') +
      (stale ? '（古い情報）' : '') : '観測記録なし';
    for (const id of ['Cc','Ex','Nexus']) {
      const state = data.health[id];
      el(id).textContent = (stale && data.observed ? '前回 ' : '') + (label[state] || '不明');
      el(id).className = !stale && state === 'ready' ? '' : 'warn';
    }
    el('message').textContent = !stale && data.health.Cc === 'ready' ?
      '中央の模擬応答を確認。実行権限は付与されません。' : '新規起動を保留。接続と照合状態を確認してください。';
    el('drafts').replaceChildren();
    for (const [name,profile] of Object.entries(data.drafts)) {
      const row = document.createElement('li');
      row.textContent = name + ' / ' + profile + '　保存済み・未申請';
      el('drafts').append(row);
    }
    if (!el('drafts').children.length) el('drafts').textContent = '登録候補なし';
  }
  async function run(path, payload) {
    if (busy) return;
    lock(true);
    el('result').textContent = '';
    try {
      if (path) {
        const r = await fetch(path, {method:'POST',headers:{'Content-Type':'application/json',
          'X-CSRF':csrf,'If-Match':version},body:JSON.stringify(payload)});
        el('result').textContent = ({201:'設定を保存しました。',409:'重複または検査中です。',
          412:'別の変更がありました。最新内容を確認してください。',422:'未対応の構成です。'})[r.status] ||
          (r.ok ? '検査が完了しました。' : '操作を拒否しました。');
      }
      await refresh();
    } catch {
      admin = false;
      for (const id of ['Cc','Ex','Nexus']) el(id).textContent = '不明';
      for (const id of ['role','drafts','stamp','result']) el(id).textContent = '';
      el('message').textContent = '再認証または再接続が必要です。';
    } finally { lock(false); }
  }
  el('reload').onclick = () => run();
  el('check').onclick = () => run('probe',{});
  el('save').onclick = () => run('candidates',{serviceId:el('service').value,profileId:el('profile').value});
  run();
  setInterval(() => run(), 30000);
})();
