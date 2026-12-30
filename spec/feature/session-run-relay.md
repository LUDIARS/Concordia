---
id: CC-SESSION-RUN-RELAY
title: 管制の台帳と各環境のワーカーをつなぐ取り次ぎ (C++ 版)
type: feature
service: concordia
domain: session-runs
status: draft
---

# 管制の台帳と各環境のワーカーをつなぐ取り次ぎ (C++ 版)

> 所属ドメイン: [`session-runs`](../domains/session-runs.domain.json)、運び方は [`service-chain`](../domains/service-chain.domain.json)

[台帳](session-runs.md) は管制の Cc に 1 つだけある。仕事を動かす PC は別の場所にあるので、その PC に**取り次ぎだけをする Cc** (ワーカー用 Cc) を置く。
もとの決定は 2026-12-30 の「AWS Cc→各環境のワーカー→実行→結果返却を自動で閉じる結合が残っている」と「Nexusへの取次であっています」。

```
依頼元 ─▶ 管制の Cc (台帳) ◀─ サービス間の通信 (wss、両側の証明書) ─ ワーカー用 Cc ◀─ 同じ PC の HTTP ─ Nexus (起動役)
                                                                              ◀─ 同じ PC の HTTP ─ ランナー ─▶ 製品
```

- ワーカーは AI も製品も動かさない。DB も控えも判断も持たない。止めても、動いている仕事と台帳は変わらない。
- Nexus とランナーは、相手が管制か取り次ぎかを知らなくてよい。口も答えも同じ。
- 送り直しは元の送り手 (Nexus・ランナー) だけがする。取り次ぎは 1 回だけ運ぶ。

## 1. 役

`CONCORDIA_ROLE` で決める。書かなければ 1 台で全部やる (今までと同じ)。知らない値なら起動しない。

| 値 | 動く物 |
|---|---|
| (なし) | 今までの Cc。ワーカーは受けない |
| `control` | 今までの Cc に、ワーカーからの待ち受けを足した物 |
| `worker` | 取り次ぎだけ。画面・DB・ほかの口は開かない |

## 2. ワーカー用 Cc の口

loopback だけで待ち受ける。別の PC から・ブラウザから・中継を通った要求は 403。答えには残させない印を付ける。

| 口 | 渡す先 | 名乗り |
|---|---|---|
| `GET /v1/nexus/session-runs`、`POST …/launch`、`POST …/receipt` | 台帳の起動役の口 | Nexus が出した拠点の番号とトークンを、そのまま |
| `POST /v1/session-runs/attempts/claim` | 台帳の `claim` | **この環境の交換用の資格をワーカーが付ける。** 来た見出しの値は使わない |
| `POST /v1/session-runs/attempts/report`、`…/finish` | 台帳の `report`・`finish` | ランナーが出した鍵を、そのまま |
| `GET /health` | (渡さない) | 要らない |

クラウドのセッションでは提供元の通信の出口が交換用の資格を付ける。ワーカーはその役をする。資格は Nexus にもランナーにも製品にも渡らない。

本文は読まずに渡し、管制の答え (状態の番号と本文) をそのまま返す。管制まで行けないときだけ、ワーカーが自分で答える。

| 答え | 意味 |
|---|---|
| 503 `control_unreachable` | 管制に届いていない。台帳は何も変わっていない |
| 503 `control_unavailable` | 管制が受け付けられない (起動の途中など)。台帳は何も変わっていない |
| 503 `control_refused` | 管制が、このワーカーを認めない |
| 504 `control_no_answer` | 送ったが答えが無い。**届いたかもしれない** |

`launch` の 504 では起動しない (許しが出ていたら、その試行は期限切れで終わる)。`claim`・`report`・`finish` は、同じ中身で送り直せば同じ答えになる。

## 3. 管制の側

別の PC からの接続では、下の 2 つの操作だけを受ける。ほかの操作 (委託など) は今までどおり同じ PC からだけ。

| 操作 | 番号 | 中身 |
|---|---|---|
| 起動役の取り次ぎ | `0x0c10` | `{call: reserved か launch か receipt, site, token, body}` |
| ランナーの取り次ぎ | `0x0c11` | `{call: claim か report か finish, proof, body}` |

答えは `{status, body}` (HTTP の口と同じ番号と本文)。契約の版は 1、断りの番号は [委託](../interface/delegation-service.md) と同じ表。

確かめる順は次のとおり。

1. 相手の証明書が、Cernere の一覧にあるそのサービスの物か (ほかのサービス間の通信と同じ)
2. そのサービスが `CONCORDIA_WORKERS` にあり、権限 `session-run:relay` を持つか
3. 拠点が、そのワーカーに任せた物か。違えば 403 `site_not_allowed`。ある PC から漏れたトークンや資格を、別の PC から使わせない
4. 拠点のトークン、交換用の資格、鍵 (台帳の決まりのまま)

`GET /v1/admin/session-runs` の `workers` に、ワーカーの名前・任せた拠点・最後に届いた時刻を出す。最後に届いた時刻だけで、今つながっているとは言わない。

## 4. 起動先の種類

起動先の `provider` は 2 つ。

| `provider` | 動く場所 | `environmentId` | 委託条件 (`eligibility`) |
|---|---|---|---|
| `claude-cloud` | クラウドのセッション | クラウドの環境の番号 | 登録に無ければ `not_cloud_eligible` で断る |
| `worker` | ワーカー用 Cc のある環境 | ワーカーの名前 | 要らない (クラウドへ出すための条件なので) |

`eligibility` は登録で省ける。書いた物は今までどおり全部の条件を確かめる。前に作った表の起動先は、全部 `claude-cloud` として読む。

## 5. 設定

管制 (`CONCORDIA_SERVICE_LINK=1`・`CONCORDIA_SESSION_RUNS=1`・`CONCORDIA_FEDERATION_LISTEN=1` も要る):

| env | 意味 |
|---|---|
| `CONCORDIA_WORKER_LISTEN` | 待ち受ける `<番地>:<port>`。loopback か Tailscale の数字の番地だけ |
| `CONCORDIA_WORKERS` | `[{"service":"concordia-worker-…","sites":["…"]}]`。1 つの拠点は 1 つのワーカーだけ |

ワーカー:

| env | 意味 |
|---|---|
| `CONCORDIA_WORKER_NAME` | Cernere の登録の名前。`concordia-worker-` で始める |
| `CONCORDIA_WORKER_CONTROL_URL` | 管制の居場所 (`wss://…`) |
| `CONCORDIA_WORKER_EXCHANGE_CREDENTIAL` | 起動先を登録したときに 1 度だけ返る資格。秘匿値 |
| `CONCORDIA_SERVICE_LINK_KEY`・`CONCORDIA_CERNERE_CLIENT_ID`・`_SECRET`・`CONCORDIA_SERVICE_LINK_CERNERE_KEYS`・`_URL` | 管制と同じ意味。値はワーカーの物 |

足りない・形が違うなら、名前だけを書いて起動しない。秘匿値は読んだら環境から消す。

## 6. 確かめた範囲

- `native/tests/worker_routes_test.cpp`: 口・付ける資格・断る要求 (管制は偽物)
- `native/tests/chain/run_relay_test.cpp`: 管制とワーカーを本物の接続 (127.0.0.1 の wss) でつなぎ、本物の台帳で予約から結果まで。任せていない拠点と資格、外した権限、管制の再起動の後の続き。Cernere・起動役・ランナーは偽物

- `native/tests/e2e/session_run_loop.mjs`: 管制・ワーカー・起動役 (Nexus の `nexus-launcher`)・ランナー (Excubitor の `excubitor-session-runner`) を、本物の実行ファイルのまま別のプロセスで動かす通しの試験。手で動かす (CTest には無い。使い方はファイルの頭)。
  Cernere・製品・Claude Code の CLI と端末・提供元の通信の出口は偽物。同じ PC の中だけで、Linux だけ

| 筋書き | 確かめること |
|---|---|
| `normal` | 依頼から結果まで。失敗した仕事は `failed`。同じ依頼の送り直しでは動かない。秘密が製品の環境とログに出ない |
| `lost_answers` | 受付・許し・結果の返事を捨てても製品は 1 回。起動の許しの返事を捨てると 0 回 |
| `cut_line` | ワーカーと管制の間が切れている間に仕事が終わっても、つながり直した後に結果が入る |
| `restarts` | 仕事の途中で起動役・ワーカー・管制を強制終了しても、仕事は続き、結果が入る |
| `doubles` | 起動役 2 つでも製品は 1 回。同じ番号のランナーは許しが出ない |
| `cancel`・`leftover` | 取消と、製品が残した子の片付け |
| `cloud_cli` | 起動役が窓を 1 つ開いて CLI を 1 回呼び、その先のランナーの結果が入る |
| `runner_killed` (`--slow`) | ランナーを強制終了すると製品も止まり、5 分で `unknown` になる |

まだ確かめていない: 本物のクラウドのセッション、別の PC の間の通信、本物の Cernere の登録、AWS の上の管制。
