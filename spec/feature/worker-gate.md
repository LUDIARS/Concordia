---
id: CC-WORKER-GATE
title: ワーカーが公開の 443 から管制へつなぐ道 (C++ 版)
type: feature
service: concordia
domain: worker-gate
status: draft
---

# ワーカーが公開の 443 から管制へつなぐ道 (C++ 版)

> 所属ドメイン: [`worker-gate`](../domains/worker-gate.domain.json)。ワーカーの側は [ワーカー](execution-worker.md)、頼みの中身は [取り次ぎ](session-run-relay.md)、正本の台帳は [台帳](session-runs.md)

もとの決定は 2026-12-30 の「公開の 443 が先」「AWSでWSSでつなぐよ」「入り口は CloudFront」「で認証はCr」(Cr = Cernere)。
Tailscale の中の道 ([取り次ぎ](session-run-relay.md)) は残す。替わるのは運び方だけで、割当・ACK・控え・二重起動を防ぐ所は同じ物を使う。

## 1. 形

```
[各環境] Nexus・ランナー ─(同じ PC の中の口)─ concordia-worker
                                                │ 外向きだけ。WSS 443、切れたら短い HTTPS
                                                ▼
                                入り口 (TLS が終わる。種類は問わない)
                                                │ 口の port へ
                                                ▼
                              管制の専用の口 (127.0.0.1) ── 台帳
```

- TLS は入り口で終わってよい。相手の確かめは TLS に頼らず、要求と答えの 1 つずつの署名で行う。入り口の業者には中身が見える。見えた値だけでは、この口で何も頼めない。
- 専用の口は、画面・管理・連合とは別の port で、loopback だけで待つ。道は `POST /worker/call` と `GET /worker/ws` の 2 つ。ほかは 404。

## 2. 包み (契約 `cc-worker-gate/1`)

```
送り手 "." 公開鍵 "." 署名 "." 中身 (JSON)
```

公開鍵は Ed25519 の 32 バイト、署名は 64 バイトで、どちらも base64url。署名の対象は、契約・向き (`ask`・`answer`)・送り手・中身を改行でつないだ物。

| 要求の中身 | 意味 |
|---|---|
| `v` | 1 |
| `id` | 要求の番号 (乱数)。使い回しを断る |
| `at` | 時刻 (管制の時計に合わせた物)。前後 60 秒まで |
| `epoch` | 管制の起動の印。違えば、何もせずに今の印を返す |
| `call` | `hello`・`connect` (WSS を開く要求だけ)・`launcher`・`attempt`・`state`・`harness` |
| `params` | 取り次ぎの中身 |
| `known` | 予約の問い合わせで、持っている答えの SHA-256。同じなら 304 で中身を返さない |

答えの中身は `node`・`id`・`epoch`・`now` と、`status`+`body` (台帳の答え) か `refused` (断った理由)。
署名の無い答えと、控えた管制の鍵の物でない答えは、「届いたか分からない」と数える。断られたとは数えない。

## 3. 登録と失効

**機械の身元の正本は Cernere。** 管制は、鍵を発行も登録も失効もしない。Cernere のサービス間の接続 (`spec/interface/service-link.md`) の一覧を受け取り、要求ごとに照らす。

| 何 | 正本 |
|---|---|
| 名前と公開鍵 (期限・失効を含む) | Cernere (`service_transport_keys`) |
| 管制につないでよいこと | Cernere (`relay_pairs`) |
| 取り次いでよいこと。`launcher`・`attempt` は `session-run:relay`、`state` は `state:put`、`harness` は `harness:put` | Cernere (`service_scopes`)。無ければ、その操作だけを 403 `scope_missing` で断る |
| 任せる拠点 | 管制 (表 `worker_site_assignments`) |

名前は Cernere の登録の名前 (`storage_slug`) で、`concordia_worker_` で始まる小文字の英数字と下線、50 文字まで。

1. 管制で、人が拠点を任せる (`POST /v1/admin/worker-nodes/:name/assign`)。一覧に、つなぎ先の案内 `ccw1.…` が出る。中身は管制の URL・名前・管制の公開鍵で、秘密は無い
2. その機械で `concordia-worker setup` に案内を貼る。鍵を作り、公開鍵と指紋を書く。秘密鍵は機械から出ない
3. Cernere で、管理者が公開鍵・組・権限を登録する。指紋を見比べる
4. `concordia-worker check` で確かめる

- 鍵の入れ替えは `setup --new-key`。Cernere に新しい鍵を足してから、ワーカーを上げ直し、古い鍵を失効させる。
- 管制の鍵を替えたら、全部の機械で案内を貼り直す。機械の鍵は変わらない。
- 失効・組の取り消し・権限の取り消しは、一覧が届いた時 (約 1 秒) に効く。開いている接続も切る。
- 正本は `worker_gate/authority.hpp` の形だけを通る。ほかの発行元に替えるときは、そこへ渡す関数を替える。

持ち主・組織・機械の名前は、Cernere にまだ欄が無い。人を外しても、その人の機械は自動では止まらない。

## 4. 確かめる順と断り方

| 順 | 見る物 | 断り |
|---|---|---|
| 1 | `Origin` が無い、`Host` が決めた名前 | 403 |
| 2 | 道、大きさ (1 MiB まで)、形 | 404・401 |
| 3 | Cernere の一覧を受け取っている | 503 `waiting_for_authority` と `Retry-After` |
| 4 | 名前と鍵が一覧にあり、署名が合う | 401。どれが違うかは書かない |
| 5 | 起動の印、時刻 | 409 `stale_epoch`・`clock`。ワーカーは 1 回だけ送り直す |
| 6 | 1 台で続けて 60 回、ならして 1 秒に 20 回まで | 429 と `Retry-After` |
| 7 | 同じ番号の使い回しでない | 409 `replayed` |
| 8 | 任せた拠点、台帳の決まり | 台帳の答えのまま |

5 より後の断りには署名が付く。記録には、名前・鍵の指紋・答えの番号だけを書く。本文・署名・資格は書かない。

## 5. 新しい起動の許し

起動の許しと実行権は、次の全部がその場でそろう時だけ出す。

| ID | 守ること |
|---|---|
| CC-GATE-INV-01 | 鍵が、最後に受け取った一覧で有効 |
| CC-GATE-INV-02 | 管制と Cernere のセッションが今開いている。閉じていれば 503 `waiting_for_authority` で、台帳は動かさない |
| CC-GATE-INV-03 | 任せた拠点の仕事で、台帳の決まり (1 回だけ・期限の内・止まっていない) を通る |
| CC-GATE-INV-04 | 動いている仕事の報告と結果は、Cernere が切れていても、最後の一覧で確かめて受ける |

INV-02 は Tailscale の道にも当てる。セッションが切れたことに気付くまで、長くて 15 秒ほどある。

## 6. ワーカーの側の動き

| | |
|---|---|
| ふだん | WSS 1 本。25 秒ごとに生きているかを確かめる |
| 切れた時・通らない時 | `POST /worker/call` に替え、WSS を開き直し続ける。間は倍々で 60 秒まで |
| 仕事の有無の問い合わせ (WSS が無い間) | 動きがある間は 5 秒、無い間は 30 秒。WSS が通らないまま 1 台が動き続けても、月に約 60 万回。失敗は倍々で 60 秒まで。前後 10% ずらす |
| `Retry-After` | その間は何も送らない (60 秒まで) |
| 同じ機械の 2 本目の接続 | 新しい方を残す |

送り直しはしない。例外は、管制が何もしていないと署名付きで言った時 (409 の `stale_epoch`・`clock`) の 1 回だけ。

## 7. 設定

管制:

| env | 意味 |
|---|---|
| `CONCORDIA_WORKER_GATE_URL` | ワーカーがつなぐ公開の URL (`https://名前`)。この名前の要求だけを受ける |
| `CONCORDIA_WORKER_GATE_PORT` | 127.0.0.1 で待つ port。入り口だけがここへ渡す |
| `CONCORDIA_WORKER_GATE_KEY` | 答えに署名する鍵 (Ed25519 の PEM)。秘匿値。読んだら環境から消す |

3 つそろった時だけ開く。`CONCORDIA_SERVICE_LINK=1`・`CONCORDIA_SESSION_RUNS=1`・`CONCORDIA_FEDERATION_LISTEN=1` も要る。
ワーカーは `CONCORDIA_WORKER_IDENTITY_PATH` (setup が作るファイルの絶対パス) を書く。`CONCORDIA_WORKER_CONTROL_URL` と両方は書けない。

## 8. 確かめた範囲

- `native/tests/worker_gate/gate_test.cpp`: 本物の口とワーカーの道を 127.0.0.1 でつなぐ。Cernere の一覧は手で書き替える
- `native/tests/chain/run_relay_test.cpp`: 一覧の読み方。本物の接続の、偽の Cernere
- `native/tests/e2e/session_run_loop.mjs --route gate`・`gate-short`: 本物の実行ファイル、TLS を終わらせる偽の入り口、偽の Cernere。登録・失効・鍵の作り直し・WSS だけの切断・Cernere の停止を含む

- 同じ通しに `--nginx <nginx>` を渡すと、本物の nginx と第 9 章のひな形を間に置く

本物の入り口 (CloudFront)、本物の Cernere、Windows、別の PC の間では、まだ確かめていない。

## 9. 入り口

入り口に要ることは次のとおり。種類は問わない。

- TLS を終わらせ、`Host` を公開の名前のまま、見出し `x-concordia-worker` と WebSocket の見出しを落とさずに渡す
- `/worker/call` と `/worker/ws` だけを渡す。画面・管理・連合の口は渡さない
- 答えを溜めない・書き換えない。本文 (1 MiB まで) と見出しを記録しない
- 15 秒までの答えを待つ。WebSocket は 25 秒ごとの確かめで保つ

CloudFront を前に置くときは、同じ機械の nginx で TLS を受ける。設定のひな形は `native/deploy/worker-entrance.conf.in`。CloudFront が付ける合言葉の見出しが無い要求を、管制に渡す前に断る。
