---
id: CC-EXECUTION-WORKER
title: 各環境に置くワーカー用 Cc (concordia-worker、C++ 版)
type: feature
service: concordia
domain: execution-worker
status: draft
---

# 各環境に置くワーカー用 Cc (concordia-worker、C++ 版)

> 所属ドメイン: [`execution-worker`](../domains/execution-worker.domain.json)。管制の側は [取り次ぎ](session-run-relay.md)、正本の台帳は [台帳](session-runs.md)

もとの決定は 2026-12-30 の「管制とワーカーは役割違うので分けたい」「親CcにWeb UIとワークフロー正本を集約、子は別バイナリ」「WebUIは管制側が持つ」。
境界の提案 (PR #32 の `CC-PARENT-WORKER-AUTHORITY`、下書き) のうち、別の実行ファイル・残す物・起動の前に意図を残すことを、ここで形にする。

## 1. 管制との境

| | 管制 (`concordia`) | ワーカー (`concordia-worker`) |
|---|---|---|
| 持つ物 | 台帳の正本、画面、編集、承認、判断カード | 受けた割当、適用済みの設定の印、まだ届いていない結果 |
| 開く物 | 画面と API、連合の口、ワーカーの待ち受け | 管制への外向きの接続と、**同じ PC の中だけの口** |
| AI | (今のまま) | 動かさない。AI の仕事は同じ PC の Nexus が起動する |
| 作り | 別のビルドの目標・別の届ける 1 組 | 同左。設定で互いに切り替わることはない |

- 管制の実行ファイルにワーカーの部品は入らず、ワーカーの実行ファイルに画面・台帳・管理の口は入らない。届ける 1 組も分ける。試験 `concordia.worker.separate` が両方を見る。
- `CONCORDIA_ROLE` は無くなった。書いてあれば、管制は起動しない (前の設定のまま、気付かずに管制として動かないように)。
- ワーカーは画面を持たない。登録・復旧・確認は CLI と、この PC の設定で行う。

## 2. 同じ PC の中だけの口

相手は Nexus の起動役と Excubitor のランナー。**Web の待受 (TCP の port) は開かない。**

- Linux: Unix ソケット。権限は 0600 で、同じ利用者のプロセスだけを受ける
- Windows: 名前付きパイプ。書けるのは作った利用者・管理者・SYSTEM だけで、ほかの PC からは断る

1 回の接続で、1 行の JSON を渡し、1 行の JSON を受け取る。契約は `cc-worker-door/1`。

```json
{ "contract": "cc-worker-door/1", "call": "claim", "proof": "", "body": "<口の本文の文字列>" }
{ "status": 200, "body": "<答えの本文の文字列>" }
```

| `call` | ほかの欄 | 相当する管制の口 |
|---|---|---|
| `reserved`・`launch`・`receipt` | `site`・`token` (拠点の名乗り)・`body` | `/v1/nexus/session-runs`、`…/launch`、`…/receipt` |
| `claim` | `body` | `/v1/session-runs/attempts/claim`。**交換用の資格はワーカーが付ける** |
| `report`・`finish` | `proof` (ランナーが受け取った鍵。`finish` は、実行権を聞いた時の乱数でもよい)・`body` | `…/report`、`…/finish` |
| `declare` | `body` (使えるモデルの一覧) | 無い。ワーカーが期限まで持つ (第 6 章) |
| `harness` | `body` (開発ツールの判定の記録の束) | 無い。ワーカーは控えず、管制の答えをそのまま返す (第 6 章) |
| `think` | `body` (考える仕事の頼み。1000 KiB まで) | 無い。管制の考える仕事の台帳へ、そのまま運ぶ。読まない・控えない・送り直さない (第 6 章) |
| `loop` | `body` (オートループの頼み。256 KiB まで) | 無い。拠点の身元を付けて、そのまま運ぶ。読まない・控えない・送り直さない (第 6 章) |
| `status` | | このワーカーの様子。数だけで、番号も中身も出さない |

`status` と `body` は、管制の台帳の口と同じ番号と本文。管制に届かないときとワーカーが自分で答えるときだけ、次の物が返る。

| 答え | 意味 |
|---|---|
| 503 `control_unreachable`・`control_unavailable`・`control_refused` | 管制の台帳は何も変わっていない |
| 504 `control_no_answer` | 送ったが答えが無い。届いたかもしれない |
| 503 `worker_record_unavailable` | 控えに書けない。許しも結果も受け取っていない |
| 200 `granted: false`、`not_assigned_here` | このワーカーが起動の許しを渡した割当ではないか、別のランナーがもう聞いた |
| 202 `kept` | 結果を預かった。管制へはワーカーが届ける。ランナーは終わってよい |

## 3. 控え

SQLite のファイル 1 つ (`CONCORDIA_WORKER_STATE_PATH`)。1 つの控えを使えるワーカーは 1 つで、別の名前のワーカーの控えなら起動しない。

| 残す物 | いつ | 消すとき |
|---|---|---|
| 割当 (試行・世代・サービス・操作・profile・起動先・要求のハッシュ・受付の番号) と進み具合 | **管制に聞く前** | 60 日動きが無ければ |
| 適用した設定の印 (ハッシュ) と時刻 | 起動したとき | 替わったとき |
| 結果の本文 | **管制へ送る前** | 管制が受け取ったら、すぐ本文を消す |

鍵・交換用の資格・拠点のトークン・ランナーの乱数・入力の値は書かない (鍵と乱数はハッシュだけ)。

進み具合は `asking → granted → claiming → claimed → ended`。`refused` と `unsure` で終わる物もある。

| ID | 守ること |
|---|---|
| CC-WORKER-INV-01 | 意図を残せなければ、管制に聞かない。許しが出ても、残せなければ渡さない |
| CC-WORKER-INV-02 | 起動の答えを失った試行 (`unsure`) と、一度聞いた試行には、二度と許しを渡さない。届かなかったと分かったときだけ、また聞ける |
| CC-WORKER-INV-03 | 起動の許しを渡していない試行の実行権は、管制に聞かずに断る。控えを失ったら、前の割当は動かない側に倒れる |
| CC-WORKER-INV-04 | 預かる結果は、その試行の鍵か、実行権が出た時の乱数を持つ相手の物だけ。違う結果には替えない |
| CC-WORKER-INV-05 | 結果は、管制が受け取ったと確かめるまで届け続ける。受け取らないと答えた物は、送るのをやめて、人が見るために残す |

作り直した後のワーカーは、ランナーの鍵を持っていない。代わりに**自分の名前で**届ける (`recover`)。管制は、起動先がそのワーカーの環境 (`provider: worker` と `environmentId`) で、
実行権を渡し終えた試行か、起動先の `relayWorker` にその名前がある試行 ([run-branch](run-branch.md)) だけを受け、台帳に `finish_by_worker` と残す。数え方はランナーの `finish` と同じ (同じ結果は `duplicate`、違う結果は `rejected`)。

## 4. 動かし方

```
concordia-worker                    # 動かし続ける。設定は環境変数
concordia-worker status             # 動いているワーカーの様子を 1 行の JSON で書く。居なければ終了コード 1
concordia-worker check              # 公開の道で、トークンが通るか、WebSocket が通るか。だめなら理由と終了コード 1
```

| env | 意味 |
|---|---|
| `CONCORDIA_WORKER_NAME` | ワーカーの名前。`concordia_worker_` で始める |
| `CONCORDIA_WORKER_ENDPOINT` | 同じ PC の中の口。Unix ソケットの絶対パス (100 文字まで) か `\\.\pipe\名前` |
| `CONCORDIA_WORKER_STATE_PATH` | 控えのファイルの絶対パス |
| `CONCORDIA_WORKER_CONTROL_URL` | 管制の居場所。`https://…` なら公開の道 ([worker-gate](worker-gate.md))、`wss://…` なら Tailscale の道 |
| `CONCORDIA_WORKER_TOKEN` | 公開の道だけ。管制の画面で出したトークン。秘匿値 |
| `CONCORDIA_WORKER_EXCHANGE_CREDENTIAL` | 起動先を登録したときに 1 度だけ返る資格。秘匿値 |
| `CONCORDIA_WORKER_TARGET_CREDENTIALS` | 任意。結果を取り次ぐクラウドの起動先の資格。`起動先=資格` を `,` でつなぐ。秘匿値 |
| `CONCORDIA_SERVICE_LINK_KEY`・`CONCORDIA_CERNERE_CLIENT_ID`・`_SECRET`・`CONCORDIA_SERVICE_LINK_CERNERE_KEYS`・`_URL` | Tailscale の道だけ。管制と同じ意味で、値はワーカーの物 |
| `CONCORDIA_WORKER_STATE` | 任意。`1` なら、自分の様子と Nexus が申告した能力を管制へ送る。既定は切 |
| `CONCORDIA_WORKER_REVISOR_URL` | 任意。同じ PC の Revisor の居場所 (`http://127.0.0.1:番号`)。書くと、その PR の状態も送る。上の `1` が要る。Cernere の登録も鍵も要らない。既定は切 |
| `CONCORDIA_WORKER_REVISOR_TOKEN` | 任意。公開の道だけ。上の Revisor の workflow token (秘匿値)。書くと、管制に置かれた審査の頼みをその Revisor に渡し、結果を返す ([審査の取り次ぎ](review-relay.md))。管制へは送らない。既定は切 |
| `CONCORDIA_WORKER_GIT_ROOTS` | 任意。公開の道だけ。git の記録を読んで管制へ返してよい作業コピーの置き場 (絶対パス。`;` でつなぐ)。既定は無しで、git は読まない ([考える仕事の委託](delegated-thinking.md) 第 4 章) |
| `CC_NOTION_TOKEN_TEAM_DISCUSSION`・`CC_NOTION_TOKEN_KNOWLEDGE_FLOW` | 任意。公開の道だけ。議論とナレッジフローのために Notion を読む連携トークン。無い種類は頼まれても受けない。秘匿値 |
| `CONCORDIA_WORKER_NOTION_API_BASE` | 試験だけ。Notion の代わりに呼ぶ、同じ PC の口 (`http://127.0.0.1:番号`) |

「任意」と書いた物のほかは全部必須。足りない・形が違うなら、名前だけを書いて終了コード 2 で終わる。秘匿値は読んだら環境から消す。

## 5. 差し替えられる所

管制への道は `worker/control.hpp` の形だけを通る。実装は 2 つ: Tailscale の中の wss と両側の証明書 (`worker/relay_control.hpp`) と、公開の 443 (`worker/gate_control.hpp`、[worker-gate](worker-gate.md))。口・控え・判断は同じ。

## 6. 管制へ送る状態と、判定の記録

管制への接続は増やさない。起動と結果を運ぶ同じ道で、操作と権限だけが違う ([取り次ぎ](session-run-relay.md) 第 2 章)。報告は別の糸で動き、止まっても仕事は進む。

### 状態 (最新だけでよい物)

封筒・番号・取り直し・新しさは [状態の写し](state-mirror.md) のまま。出どころは 2 つ。

- `worker`: 自分の様子 (版、使っている道、設定の印、開いている割当の数、預かっている結果の数、申告の期限) と、能力。5 秒ごとに見て、変わった分だけ送る。
- `revisor`: 同じ PC の Revisor の PR。Revisor の、同じ PC だけの読み取りの口 (`GET /v1/state/wait` と `GET /v1/state/local-prs`) で読む。ワーカーは Cernere に登録しないので、サービス間の接続は使わない。
  この口が無い版の Revisor なら `revisor refused (404)` と残して、間を空けて聞き直す。写しは「古い」になり、合格にはならない。

渡せなければ同じ封筒を持って、間を倍々に 60 秒まで空ける。封筒の相手の欄はどちらもワーカーの名前、世代はいつも 1。身元は接続 (証明書かトークン) で決まり、世代に当たる物はワーカーに渡らないため。

### 能力 (`declare`)

正本は Nexus。ワーカーは確かめ直さず、足さない。

```json
{ "schemaVersion": 1, "observedAt": "…", "expiresAt": "…", "settingsVersion": "…",
  "capabilities": [ { "provider": "…", "model": "…", "version": "…", "operations": ["run"], "efforts": ["high"], "available": true, "reason": null } ] }
```

- 1 回の申告で全部を入れ替える。200 件、128 KiB まで。`provider`・`model`・`version` の同じ組は 1 件。
- `observedAt` が、期限の内の物より古い申告は断る。遅れて届いた前の申告で、新しい物を戻さないため。同じ時刻は送り直しとして受け、期限が切れた後は比べない。
- **新しさは `expiresAt` で見る。** 仕事を割り当てる側も、画面も、期限の過ぎた能力を使えると数えない。
- 期限は 1 時間まで。過ぎたら一覧から外し、管制の写しからも消える。ワーカーは控えに書かないので、上がり直すと次の申告まで空になる。
- 残量・契約プラン・鍵の欄は無い。知らない欄があれば全部を断り、前の申告のまま。

### 判定の記録 (`harness`、1 件も失えない物)

控えるのは Nexus だけ。管制が受けたと答えた番号の後ろを、Nexus が送り直す。控えを 2 か所に作ると、どちらが正しいか決められないので、ワーカーは預からない。

束は 1 つの試行 (`workflowRunId`・`nodeId`・`attempt`) の分だけ。256 KiB まで。どの束にも `schemaVersion`・`orgId`・`environmentId`・`workerId` が要る。

| `kind` | 中身 |
|---|---|
| `events` | 続いた番号の記録 1〜500 件。`eventId`、`evaluationId`、`ruleId`、`sequence`、`observedAt`、`severity`、`decision`、`summary`、`evidenceRef` |
| `gap` | 送れなくなった番号の範囲 `from`〜`to` と、決まった理由の語 `reason` |
| `close` | 試行の最後の番号 `lastSequence` |

- ワーカーは、知らない欄、続いていない番号、鍵の形をした文、改行、ほかのワーカーの名前を、管制へ送る前に断る。生のコマンド・引数・パス・例外の文には欄が無い。
- `ruleId` が無くてよいのは、許した (`allow`) 時だけ。
- `environmentId`・試行が、管制の渡した割当と合うかは管制が照らす。**管制にはまだ受ける台帳が無く、いつも 503 `harness_not_kept` と答える。** 記録は Nexus の側に残る。

### 考える仕事 (`think`)

管制が頼む「考える仕事」(ナレッジ検索・議論など) を、同じ PC の Nexus と管制の台帳の間で運ぶ。契約は `cc-thinking/1` で、本文 `{op, …}` は台帳と Nexus の物。ここは中を見ない。

- 本文には、チームの投稿や記事が入る。だから、起動や結果の取り次ぎとは別の許しにした。**トークンを出す時に「考える仕事も任せる」と選んだワーカーだけ**が運べる。ほかは 403 `thinking_not_allowed`
- 返事を失ったら、同じ `claim` で Nexus が聞き直す。ワーカーは送り直さず、控えにもログにも残さない
- 公開の道だけ。Tailscale の道には操作を作っていないので、503 `thinking_not_open`
- 管制の旗 `CONCORDIA_DELEGATED_THINKING` が切 (既定) なら、許しがあっても 503 `thinking_not_open`。台帳は [管制の考える仕事を、環境の Nexus に委託する](delegated-thinking.md)

### オートループ (`loop`)

同じ PC の Nexus が回すオートループの、状況・作業の届け出・結果・設定・カード・返事を運ぶ。契約は `cc-loop/1`。操作と断り方は [ワーカーが公開の 443 から管制へつなぐ道](worker-gate.md) 第 10 章。

- 名乗る拠点は、トークンが決める。Nexus は拠点のトークンを持たなくてよい
- **トークンを出す時に「オートループを任せる拠点」を選んだワーカーだけ**が運べる
- 公開の道だけ。Tailscale の道は 503 `loop_not_open`

## 7. 確かめた範囲

- `native/tests/worker/desk_test.cpp`: 判断と控え (管制は偽物)
- `native/tests/worker/reports_test.cpp`: 様子と能力の報告、Revisor を読む口。写しと HTTP は本物、管制への道と Revisor の答えは偽物
- `native/tests/worker/door_test.cpp`: 本物の Unix ソケットと名前付きパイプ
- `native/tests/chain/run_relay_test.cpp`: 本物の接続と台帳で、`recover`、状態を含む
- `native/tests/worker/separate.cmake`: 2 つの実行ファイルと届ける 1 組の中身
- `native/tests/e2e/session_run_loop.mjs`: 本物の実行ファイルの通し ([取り次ぎ](session-run-relay.md) 第 5 章)。ワーカーの TCP の待受が 0 であることも見る

## まだ無い物

- 親の画面からの設定の配布と署名、工程 (stepId) ごとの割当、能力での選択
- 判定の記録を受ける管制の台帳、Excubitor のサービスの状態
- 本社のほかのサービス (Actio など) に、管制から頼むための取り次ぎ。Revisor の審査は [審査の取り次ぎ](review-relay.md) にある
- 本社PC・別の PC の間での確かめ
