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
| `report`・`finish` | `proof` (ランナーが受け取った鍵)・`body` | `…/report`、`…/finish` |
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
| CC-WORKER-INV-04 | 預かる結果は、その試行の鍵を持つランナーの物だけ。違う結果には替えない |
| CC-WORKER-INV-05 | 結果は、管制が受け取ったと確かめるまで届け続ける。受け取らないと答えた物は、送るのをやめて、人が見るために残す |

作り直した後のワーカーは、ランナーの鍵を持っていない。代わりに**自分の名前で**届ける (`recover`)。管制は、起動先がそのワーカーの環境 (`provider: worker` と `environmentId`) で、
実行権を渡し終えた試行だけを受け、台帳に `finish_by_worker` と残す。数え方はランナーの `finish` と同じ (同じ結果は `duplicate`、違う結果は `rejected`)。

## 4. 動かし方

```
concordia-worker                    # 動かし続ける。設定は環境変数
concordia-worker status             # 動いているワーカーの様子を 1 行の JSON で書く。居なければ終了コード 1
concordia-worker setup [--new-key]  # 公開の道の初めの設定と復旧。つなぎ先の案内を標準入力から読み、公開鍵と指紋を書く
concordia-worker show               # この機械の名前・管制・公開鍵・指紋
concordia-worker check              # 管制に認められるか、WebSocket が通るか。だめなら理由と終了コード 1
```

| env | 意味 |
|---|---|
| `CONCORDIA_WORKER_NAME` | Cernere の登録の名前。`concordia_worker_` で始める |
| `CONCORDIA_WORKER_ENDPOINT` | 同じ PC の中の口。Unix ソケットの絶対パス (100 文字まで) か `\\.\pipe\名前` |
| `CONCORDIA_WORKER_STATE_PATH` | 控えのファイルの絶対パス |
| `CONCORDIA_WORKER_IDENTITY_PATH` | 公開の道 ([worker-gate](worker-gate.md)) で使う、この機械の身元のファイル |
| `CONCORDIA_WORKER_CONTROL_URL` | Tailscale の道で使う、管制の居場所 (`wss://…`)。上とどちらか片方だけ |
| `CONCORDIA_WORKER_EXCHANGE_CREDENTIAL` | 起動先を登録したときに 1 度だけ返る資格。秘匿値 |
| `CONCORDIA_SERVICE_LINK_KEY`・`CONCORDIA_CERNERE_CLIENT_ID`・`_SECRET`・`CONCORDIA_SERVICE_LINK_CERNERE_KEYS`・`_URL` | Tailscale の道だけ。管制と同じ意味で、値はワーカーの物 |

公開の道では、名前は身元のファイルにあるので `CONCORDIA_WORKER_NAME` は要らない (書くなら同じ名前)。それ以外は全部必須。足りない・形が違うなら、名前だけを書いて終了コード 2 で終わる。秘匿値は読んだら環境から消す。

## 5. 差し替えられる所

管制への道は `worker/control.hpp` の形だけを通る。実装は 2 つ: Tailscale の中の wss と両側の証明書 (`worker/relay_control.hpp`) と、公開の 443 (`worker/gate_control.hpp`、[worker-gate](worker-gate.md))。口・控え・判断は同じ。

## 6. 確かめた範囲

- `native/tests/worker/desk_test.cpp`: 判断と控え (管制は偽物)
- `native/tests/worker/door_test.cpp`: 本物の Unix ソケットと名前付きパイプ
- `native/tests/chain/run_relay_test.cpp`: 本物の接続と台帳で、`recover` を含む
- `native/tests/worker/separate.cmake`: 2 つの実行ファイルと届ける 1 組の中身
- `native/tests/e2e/session_run_loop.mjs`: 本物の実行ファイルの通し ([取り次ぎ](session-run-relay.md) 第 5 章)。ワーカーの TCP の待受が 0 であることも見る

## まだ無い物

- 親の画面からの設定の配布と署名、工程 (stepId) ごとの割当、能力での選択
- 本社のほかのサービス (Revisor・Actio など) への取り次ぎ
- 本社PC・別の PC の間・本物の Cernere での確かめ
