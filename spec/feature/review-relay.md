---
id: CC-REVIEW-RELAY
title: 離れた所の Revisor への審査の取り次ぎ (C++ 版)
type: feature
service: concordia
domain: review-relay
status: draft
---

# 離れた所の Revisor への審査の取り次ぎ (C++ 版)

> 所属ドメイン: [`review-relay`](../domains/review-relay.domain.json)

管制を別の PC に移すと、Revisor のある PC に直に頼めなくなる。管制に審査の頼みを置き、Revisor と同じ PC のワーカー (`concordia-worker`) が受け取って渡し、結果を返す。
離れた所から様子を読む方は [子から受けた状態の写し](state-mirror.md) で、この章では、それを見せる口だけを足す。
価値は UX-CC-W3 (終わったこと、通ったこと、マージしたことを取り違えない) と UX-CC-W5 (中断しても安全に続けられる)。

**既定は両側とも切。** 画面はまだ無く、口だけである。

## 1. 変えない決まり

- 管制は Revisor につながらない。Revisor の鍵も持たない。鍵は、ワーカーのある PC の設定にだけある。
- できるのは、枝を審査に出すことと、もうある PR の審査をやり直すことだけ。マージ・取り下げ・優先の枠・審査の飛ばしは、形が無いので頼めない。
  審査に通った後の自動マージは Revisor の設定で決まり、ここでは変えない。
- 頼むのは人だけ。AI の道具と画面の会話の AI からは頼めない。
- 頼む相手は 1 台で、頼む時に名前で決める。答えが無くても、ほかのワーカーへ渡し直さない。
- 「通った」 (`passed`) と書くのは、Revisor が受け付けた時の head が最後まで変わらず、Revisor がその head を見て `test_ok` とした時だけ。ワーカーは様子を返すだけで、結論は台帳が決める。
- Revisor の断りの文は運ばない。PC の中の場所を含みうるので、`REVISOR_…` の符号だけを返す。

## 2. 役割と許し

| 部品 | すること | しないこと |
|---|---|---|
| `review_relay/ledger` (管制) | 頼みを 1 つずつ残し、決めたワーカーにだけ渡し、結論を決める | Revisor につなぐ |
| `worker/reviews` (子) | 台帳の続きを聞き、同じ PC の Revisor に頼み、終わるまで見る | 控えを残す。マージする |
| `http/review_order_routes` (管制) | 人の頼みを受け、一覧と写しを見せる | |

運べるのは、**トークンを出す時に「審査の頼みも任せる」を選んだワーカーだけ** ([ワーカーが公開の 443 から管制へつなぐ道](worker-gate.md) 第 3 章)。既定は任せない。ほかは 403 `reviews_not_allowed`。
Tailscale の道には操作を作っていないので、503 `review_not_open`。

### 組織の分離

組織ごとに、管制も、トークンの登録簿も、台帳も、写しも別である。別の組織のワーカーは、同じ名前でも、同じ Cernere に登録があっても、こちらの管制から次のように断られる。

| 来た物 | 状態の報告 | 審査の頼み |
|---|---|---|
| 別の組織の管制が出したトークン (公開の道) | 401 | 401 |
| 同じ Cernere の、許しの無い登録 (Tailscale の道) | つながらない | 操作が無い |
| 同じ Cernere の、許しを間違えて付けた登録 (Tailscale の道) | `CONCORDIA_WORKERS` に無いので断る | 操作が無い |

Revisor の側の分離 (サービス間の接続) は、Revisor の `spec/interface/service-link.md` にある。
**同じ PC の Revisor を、2 つの組織のワーカーで分けて使わない。** 同じ PC の中の読み取りの口は鍵を求めないので、その PC のどのプログラムからも読める。

## 3. 台帳

| 段 | 意味 | 次 |
|---|---|---|
| `waiting` | 置いた。まだ Revisor に頼んでいない | ワーカーが `begin` すれば `asking`。30 分始まらなければ閉じる (`expired`) |
| `asking` | 頼み始めた。始まったかもしれない | Revisor が受け付ければ `reviewing`。1 時間決まらなければ閉じる (`unknown`) |
| `reviewing` | Revisor が受け付けた。PR の番号と head が分かる | 終われば閉じる。ワーカーが 12 時間黙れば閉じる (`unknown`) |
| `closed` | 終わり。変わらない | 90 日で消す |

結論 (`outcome`): `passed`、`not_passed`、`superseded` (受け付けた head と違う head の結果、または終わる前に閉じた PR)、`failed` (頼めなかった。`reason` に符号)、`expired`、`unknown` (分からない。通ったとは読まない)。

- `idempotencyKey` が同じ頼みは 1 つ。中身が違えば 409 `conflict`。
- 1 台が抱えるのは 50 件まで。
- 秘密の形をした文字を含む頼みは受けない。

ワーカーの操作は、公開の道の `review` で運ぶ。契約は `cc-review-relay/1`、本文は `{contract, op, …}`。

| `op` | 本文 | すること |
|---|---|---|
| `work` | | 自分に宛てた、開いている頼みと、その段を返す |
| `begin` | `id`, `before?` | Revisor に頼む直前。`before` は、やり直しの前の審査の番号 |
| `accepted` | `id`, `pr {localPrId, number, headSha, jobId?}` | Revisor が受け付けた。やり直しは、頼んだ PR と head でなければ 409 `other_review` |
| `close` | `id` と、`review {checkStatus, prStatus, headSha, reviewedHeadSha}` か `reason` | 終わり |

ほかのワーカーの頼みは、有ることも言わず 404 `order_not_found`。段が合わなければ 409 `order_moved`。

## 4. 答えを失った時

ワーカーは何も覚えず、毎回 `work` で台帳の段を聞いて、その続きをする。

| 失った物 | 次にすること | 2 度始めない理由 |
|---|---|---|
| `begin` の答え | `asking` の続きから | まだ頼んでいないか、下と同じ |
| 提出の答え | 同じ提出をもう一度送る | Revisor が、同じ head の提出を 1 つにまとめる |
| やり直しの答え | PR を読み、審査の番号が `before` と違えば、始まったとみなす | 番号が同じ時だけ、もう一度頼む |
| `accepted`・`close` の答え | 段が進んでいれば、その続き | 台帳は前へしか進まない |

## 5. 管制の口

| 口 | 内容 | 使える人 |
|---|---|---|
| `GET /v1/admin/service-states` | 状態の写し。出どころごとに `collection`・`stale`・`observedAt`・`items` | 管理者、公開側でない loopback、許したクライアントの鍵 |
| `GET /v1/admin/review-orders`、`/:id` | 頼みと結論。PR の本文は返さない | 同じ |
| `POST /v1/admin/review-orders` | `{worker, kind, idempotencyKey, ask}`。受けたら 202 | 管理トークンか、管理者のログイン |

`ask` は、`submit` なら `{repository, headRef, title, body, baseRef?, author?}`、`review` なら `{localPrId, headSha}`。知らない項目は 400。

## 6. 設定

| 側 | 名前 | 内容 |
|---|---|---|
| 管制 | `CONCORDIA_REVIEW_RELAY` | `1` で受ける。`CONCORDIA_WORKER_GATE_URL` と `CONCORDIA_DB_PATH` が要る。切なら 503 `review_not_open` |
| 管制 | `CONCORDIA_STATE_MIRROR_DB_PATH` | 状態の写しを受ける。無ければ 503 `state_not_kept` |
| ワーカー | `CONCORDIA_WORKER_REVISOR_TOKEN` | その PC の Revisor の workflow token。秘匿値。書くと頼みを受ける。`CONCORDIA_WORKER_REVISOR_URL` と公開の道が要る |

## 7. 試験

どれも、偽の Cernere・その場で作るトークン・その場の DB で行う隔離した試験で、正式な合格ではない。

| 試験 | 本物 | 偽物 |
|---|---|---|
| `review_relay` (CTest) | 台帳と SQLite、管制の口 | ワーカー、時計 |
| `worker.reviews` (CTest) | 台帳、ワーカーの受け渡し | 管制への道、Revisor |
| `worker.gate`・`chain.run_relay` の「組織の分離」 (CTest) | 2 つの管制の台帳・写し・トークンの登録簿、WSS と HTTPS の道、相互の証明書の接続 | Cernere |
| `tests/e2e/review_relay_revisor.mjs` (手で動かす) | Revisor のサーバー・審査のワーカー・DB、子の受け渡し、台帳 | 審査の中の解析、子と管制の接続 |

## 8. まだ無い物

- 頼む画面と、`concordia-cli` からの頼み
- 審査の途中の様子を、頼みの側で細かく見せること (様子は状態の写しで読む)
- Tailscale の道
