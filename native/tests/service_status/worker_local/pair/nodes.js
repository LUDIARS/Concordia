let token;
const rows = document.querySelector('#rows');
const labels = {online:'接続中',offline:'切断',unpaired:'未登録',paired:'登録済み',pending:'配信受付・承認待ち',
  hold:'本社の実行資格待ち',verified:'模擬資格の検査済み',revoked:'解除済み'};
async function load(action){
  const result = document.querySelector('#status');
  try {
    if(action){
      const r = await fetch('network',{method:'POST',headers:{'Content-Type':'application/json','X-CSRF':token},body:JSON.stringify(action)});
      if(!r.ok) throw Error();
    }
    const r = await fetch('network');
    if(!r.ok) throw Error();
    token=r.headers.get('X-CSRF');
    const data=await r.json();
    document.querySelector('h1').textContent=data.parent?'親 Cc　/　登録ノード':'子ワーカー　/　親 Cc 接続';
    result.textContent='隔離用の固定親に接続　·　観測 '+new Date().toLocaleTimeString('ja-JP');
    rows.replaceChildren();
    for(const n of data.rows){
      const box=document.createElement('section');
      const add=(tag,text)=>{const item=document.createElement(tag);item.textContent=text;box.append(item);return item};
      add('h2',(n.owner||'所有者の確認前')+'　·　'+labels[n.state]);
      if(n.work) add('p',labels[n.work]);
      if(n.node) add('p',n.env+' / '+n.cap+'　'+n.node);
      const button=(title,op)=>{add('button',title).onclick=()=>load({op,node:n.node||''})};
      if(data.parent){
        add('p','最終通信 '+(n.seen?new Date(n.seen*1000).toLocaleString('ja-JP'):'未接続')+'　未ACK '+n.pending);
        if(n.state!=='revoked'){
          button('状態確認フロー v1 を配信','send');
          button('登録を解除','remove');
        }
      }else if(!n.node)button('受け取った登録リンクを使用','pair');
      rows.append(box);
    }
  }catch{rows.replaceChildren();result.textContent='操作を保留しました。再認証・登録状態を確認してください。'}
}
document.querySelector('#refresh').onclick=()=>load();
load();
