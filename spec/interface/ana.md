---
type: interface
title: "運営エンジン (ANA) の API"
service: concordia
domain: ana-engine
status: implemented
related:
  - ../feature/ana-cc.md
updated: 2026-12-25
---

# 運営エンジン (ANA) の API

一覧と共通の決まりは [README.md](README.md)。設計、役割、まだ開かないものは [ana-cc.md](../feature/ana-cc.md) の 5 章が正本で、ここには口の形だけを書く。

## 共通

- `CONCORDIA_ANA=1` のときだけある。切なら 404。
- 公開側には 404 を返す。設定の `publicHost` が `true` で、SSO を通った人だけに答える。
- 書くには、本人と確かめられることと、設定に書いた役割が要る。`operator` は運営の操作、判断はフローが指す役割。
- 書く口は `Content-Type: application/json` だけを受ける。別のサイトの画面からの要求は断る。本文は 64 KiB まで。
- error は `{"error": <名前>, "message": <日本語>}`。ほかの API と形が違う。
- 時刻は UTC の ISO 8601。`cache-control: no-store` を付ける。
- 要求は、運営エンジンの専用の列で答える。

どの書く口にも共通の error:

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `identity_required` | 403 | 本人と確かめられない | ソロは管理トークン、組織は公開ホストから入る |
| `cross_origin` | 403 | 別のオリジンの画面 | |
| `forbidden` | 403 | 役割が無い | 設定に役割を書く |
| `json_required` | 415 | 本文の種類が違う | |
| `too_large` | 413 | 64 KiB 超 | |
| `invalid_json` | 400 | map でない | |
| `invalid_input` | 422 | 項目が合わない。知らない項目も断る | `message` を読む |
| `internal_error` | 500 | 自分の失敗。受け付けたかは不明 | `ana.run` で確かめる |

## ana.page

`GET /ana`。運営の画面 (HTML 1 枚)。外の資源を読まず、画面の中から下の口を呼ぶ。`GET` 以外は 405。

| 入力・状況 | 期待結果 |
|---|---|
| 続けて 2 回開く | 毎回違う nonce が付く。テスト済み: `ana/surface_routes_test.cpp` |
| 公開側 | 404。テスト済み: 同じ |

## ana.runs

`GET /v1/ana/runs?limit=`。`limit` は 1〜200 (既定 50)。値域の外は 422 `invalid_input`。
応答は `runs` の配列。進行中のものは、`limit` に数えず全部入る。

| 項目 | 型 | 内容 |
|---|---|---|
| `id`、`work`、`title`、`project`、`flow`、`flowSummary` | 文字列 | |
| `status`、`statusText`、`state`、`stateText` | 文字列 | `…Text` は人が読む文 |
| `stalled`、`unsure`、`needsPerson` | 真偽 | 滞留、結果が不明、人の手が要る |
| `createdAt`、`updatedAt` | 文字列 | |
| `finishedAt`、`why`、`next`、`reason`、`message` | 文字列 | 無ければ項目が無い |

| 入力・状況 | 期待結果 |
|---|---|
| `limit=1` で、進行中が 3 件 | 進行中の 3 件は全部入る |
| `limit=201` | 422。テスト済み: `ana/surface_routes_test.cpp` |

## ana.run

`GET /v1/ana/runs/:id`。無ければ 404 `run_not_found`。

応答は `run` ([`ana.runs`](#anaruns) の項目に `requester`、`startedBy`、`flowRev`、`met`、`parent` を足した物)、`steps`、`kicks` (サービスへ頼んだ記録)、
`decisions`、`history` (最大 2000 件)、`historyCut` (古い分を落としたか)、`trace`。取消があれば `cancel`、公開の対象があれば `publication` が付く。

| 入力・状況 | 期待結果 |
|---|---|
| 進んでいる run | 通った工程と頼んだ記録が並ぶ。テスト済み: `ana/surface_routes_test.cpp` |
| 履歴が 2000 件を超える | 新しい 2000 件と `historyCut: true` |

## ana.decisions

`GET /v1/ana/decisions`。今、答えられる判断だけを返す。応答は `decisions` と `viewer.verified` (本人と確かめられたか)。

| 項目 | 型 | 内容 |
|---|---|---|
| `id`、`rev` | 文字列、整数 | 答えるときに両方が要る |
| `run`、`project`、`title`、`command`、`reason`、`role`、`status` | 文字列 | |
| `attempt` | 整数 | |
| `createdAt`、`expiresAt` | 文字列 | |
| `then` | map | `allow`、`deny`、`expire` (それぞれ何が起きるか)、`writes` |
| `request` | 配列 | 頼む内容。`{name, value}` |
| `canAnswer` | 真偽 | 見ている人が答えられるか |
| `target`、`choice`、`settledBy`、`settledAt`、`taskRevision`、`inputHash`、`idem`、`pin` | | ある物だけ |

| 入力・状況 | 期待結果 |
|---|---|
| 役割の無い人 | `canAnswer: false`。テスト済み: `ana/surface_routes_test.cpp` |
| 一時停止中の run の判断 | 出ない |

## ana.services

`GET /v1/ana/services`。応答は `services` の配列。各行は `service`、`ready`、`allowedSubjects`、`allowedProjects`、`approvedWrites`。
宣言を読めていれば `summary`、`revision`、`declRev`、`actions` が、使えなければ `problem` が付く。

| 入力・状況 | 期待結果 |
|---|---|
| 宣言が読めない | `ready: false` と `problem`。テスト済み: `ana/surface_routes_test.cpp` |
| 登録が無い | 空の配列 |

## ana.flows

`GET /v1/ana/flows?project=`。応答は `flows` の配列。各行は `flow`、`rev`、`summary`、`digest`、`byPerson`、`bySchedule`、`needsEntity`、`needsPublication`、
`projects` (`project`、`startable`、`problems`)。`project` を省くと、設定に出てくるプロジェクトの全部を確かめる。形が違えば 422。

| 入力・状況 | 期待結果 |
|---|---|
| 要るサービスが使えない | `startable: false` と理由。テスト済み: `ana/surface_routes_test.cpp` |
| `project=a b` | 422 |

## ana.metrics

`GET /v1/ana/metrics?sinceHours=`。`sinceHours` は 1〜2160 (既定 168)。台帳の履歴を区切って読む。

応答は `since`、`until`、`sinceHours`、`runs`、`results`、`requests`、`decisions` などの数、人の待ちと処理の時間 (`count`、`medianMs`、`p90Ms`、`maxMs`)、
`unmeasured` (測れないものの名前)。数え方は [ana-cc.md](../feature/ana-cc.md) の 5.4。

| 入力・状況 | 期待結果 |
|---|---|
| 記録が無い | 数は 0。時間は `count: 0` だけ |
| `sinceHours=2161` | 422 |

## ana.start

| 項目 | 内容 |
|---|---|
| 目的 | 人が、登録したフローを始める |
| 口 | `POST /v1/ana/runs` |
| 版 | 1 |
| 認可 | そのプロジェクトの `operator` |
| 副作用 | 台帳に run を書き、フローのとおりにサービスへ頼む |
| `timeoutMs` | フローの定義の期限。人の判断を待つ間は止める |
| `retainMs` | 86400000。その後も `ana.run` で読める |
| `durable` / `cancel` | `true` / `cooperative` |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `project` | ID | 必須 | |
| `flow` | 名前 | 必須 | 登録したフロー |
| `startKey` | ID | 必須 | 同じ値で送り直すと、前の run を返す |
| `inputs` | map | 任意 | フローの入力 |
| `entity`、`publicationTargetId` | ID | フローによる | 公開の対象は、設定に登録した物だけ |
| `taskId` | ID | 任意 | Actio のタスク |
| `title` | 文字列 | `taskId` が無ければ必須 | |
| `criteria` | map | 任意 | タスクの完了条件からフローの条件への対応。64 件まで |
| `preconditionsConfirmed` | 真偽 | 任意 | 前提を人が確かめたか |

### チェーンの形

根は run。子は、フローの工程を通った順に、実行中に足す。工程が別の工程へ戻れば、`key` に回数を入れて新しい単位を足す。

```text
ana-run
├─ basis                         タスクを読む (`taskId` があるとき)
├─ step × 通った回数 (上限 64、順)   after 一つ前の step
│  ├─ decision                   人の判断を待つ (要る工程だけ)
│  └─ call       after decision  サービスへ頼む (要る工程だけ)
└─ completion    after 最後の step   証跡で終わりを確かめる
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `basis` | - | 必須 | `revision:文字列` | `task-not-found` (不可)、`task-unavailable` (可) | `actio` | 上限 10 秒 |
| `step`。`key` は工程と回数 | 前の `step` | 任意 | `state:名前, outcome?` | `child-failed`。次に進む先はフローが決める | 自分 | フローによる |
| `decision` | - | 必須 | `choice:名前` | `denied`、`expired` (不可) | 人 | 期限はフローによる。90 日まで |
| `call` | `decision` | 必須 | サービスの結果 | サービスの宣言 | 各サービス | サービスの宣言 |
| `completion` | 最後の `step` | 必須 | `complete:真偽, gaps:整数` | `evidence-missing` | 自分、`revisor`、git | 上限 30 秒 |

- 自分の分の深さは 3。サービスに残せるのは 5 段。
- `call` ごとの `unitLimit` は、256 から自分の分 (最大 195) を引いた残りを割る。足りなければ、その `call` を `CHAIN_LIMIT` で終え、理由を run に残す。
- run の正本は台帳で、チェーンは見せ方である。台帳の `unsure` は、チェーンでは `effect: "unknown"` にする。

### 応答とエラー

今の応答は 200 で、始めたところまで。`run` ([`ana.runs`](#anaruns) の項目) と `existing` (前の run を返したか)。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `unknown_flow` | 404 | フローが無い | |
| `unknown_target`、`needs_mapping`、`needs_confirmation`、`invalid` | 422 | 公開の対象、条件の対応、前提の確かめが足りない | `message` のとおり足す |
| `unready`、`busy`、`conflict` | 409 | サービスが使えない、同じ対象が進行中、同じ `startKey` で中身が違う | `ana.flows` で確かめる |
| `task_not_found` / `task_invalid_reference` / `task_unavailable` | 404 / 422 / 503 | Actio のタスクが読めない | |

| 入力・状況 | 期待結果 |
|---|---|
| 役割のある人が始める | 200、`existing: false`。テスト済み: `ana/surface_routes_test.cpp` |
| 同じ `startKey` で送り直す | 前の run、`existing: true` |
| 役割が無い | 403。Actio を読みに行かない |
| 人の判断で止まる | チェーンでは `pending` のまま。`decision` が `accepted` |

切り替え: 今の口は 1 回の応答で終わり、進みは `ana.run` を読み直して知る。画面が push で受け取るようになり、14 日間呼び出しが無ければ、今の形をやめる。

## ana.cancel と ほかの操作

`POST /v1/ana/runs/:id/<操作>`。始めた本人か、そのプロジェクトの `operator` ができる。応答は 200 で `run` (今の行)。

| 操作 | すること |
|---|---|
| `cancel` | 取消を頼む。止まったことを確かめるまで、終わりにしない |
| `pause`、`resume` | 次の工程へ進めるのを止める、戻す。頼み済みの仕事は止めない |
| `recheck` | 結果が不明な仕事を、相手に聞き直す。送り直さない |
| `reauthenticate` | 本人の確かめ直しで止まった工程を、もう一度進める |

本文は `{}`。`cancel` だけが `reason` (名前の形、任意) を受ける。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `run_not_found` | 404 | 無い ID | |
| `not_possible_now` | 409 | その状態ではできない。`message` に理由 | 読み直す |

| 入力・状況 | 期待結果 |
|---|---|
| 進行中を `cancel` | 200。取消の確認中になる。テスト済み: `ana/surface_routes_test.cpp` |
| 終わった run を `pause` | 409 |

チェーンでは、`cancel` は `CancelChain` に当たる。

## ana.answer

`POST /v1/ana/decisions/:id`。判断に答える。フローが指す役割が要る。

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `rev` | 整数 | 必須 | 1 以上。見ていた判断の版 |
| `choice` | 文字列 | 必須 | `allow`、`deny`、`hold`、`request-cancel` |
| `reason` | 名前 | 任意 | |

応答は 200 で `outcome` (`allowed`、`denied`、`held`、`replayed`、`cancelling`)、`message`、`run` (あれば)。
同じ答えを送り直すと `replayed` になり、二度は進まない。

| status | 条件 | 復旧 |
|---|---|---|
| 404 | 判断が無い | |
| 403 | 本人と確かめられない、役割が無い | |
| 409 | 期限切れ、ほかの答えが先に決まった、版が変わった、run が先へ進んだ | `ana.decisions` を読み直す |

| 入力・状況 | 期待結果 |
|---|---|
| 役割のある人が `allow` | 次の工程へ進む。テスト済み: `ana/surface_routes_test.cpp` |
| 期限の後 | 409。何も送らない。テスト済み: 同じ |

## ana.transfer-receipt

`POST /v1/ana/works/:id/transfer-receipt`。公開の作業で、成果を別の場所へ運んだ証拠を足す。`operator` が要る。

本文は搬送受領証。形は [ana-cc.md](../feature/ana-cc.md) と `native/src/ana/evidence/completion.hpp` が正本。応答は 200 `{"accepted": true}`。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `work_not_found` | 404 | 仕事が無い | |
| `no_publication` | 409 | 公開の対象を持たない仕事 | |
| `wrong_work` | 422 | 別の仕事か、別の対象の受領証 | |
| `not_accepted` | 409 | 前の証拠と合わない | `message` を読む |

| 入力・状況 | 期待結果 |
|---|---|
| この仕事の受領証 | 200。足りない証跡が一つ減る。テスト済み: `ana/surface_routes_test.cpp` |
| 別の仕事の受領証 | 422 |

## ana.rebase

`POST /v1/ana/works/:id/rebase`。Actio のタスクが変わったとき、条件を読み直す。`operator` が要る。本文は `{}`。

応答は 200 で `changed` (変わったか) と `revision` (今の版)。変わっていれば、開いている判断は作り直される。送り直してよい。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `no_task`、`closed` | 409 | タスクに結び付いていない、終わっている | |
| `task_not_found` / `task_unavailable` など | 404 / 409 / 422 / 503 | タスクが読めない | |

| 入力・状況 | 期待結果 |
|---|---|
| 完了条件が増えた | `changed: true`。人にもう一度聞く。テスト済み: `ana/surface_routes_test.cpp` |
| 変わっていない | `changed: false` |

## ana.report-event

サービスが、頼まれた仕事の途中と終わりを知らせる口。[サービス共通操作契約](https://github.com/LUDIARS/AIFormat/blob/main/protocol/service-operations.md)の `ReportEvent` で、
HTTP ではなくサービス間通信 (TLS、`ludiars-service/2`) で受ける。要求と結果の形は契約が正本。

- 設定に wire の待ち受けを書いたときだけ開く。相手は TLS の鍵の指紋で見分ける。
- **資格を確かめる部品がまだ無いので、鍵の合う相手でも全部断る。** 開く条件は [ana-cc.md](../feature/ana-cc.md) の 5.3。
- 接続は 32 本、1 本で同時に 16 件、働き手は 4。30 秒で答えられなければ `UNAVAILABLE` (再試行可)。

| 入力・状況 | 期待結果 |
|---|---|
| 今の設定で、鍵の合うサービスが送る | 資格の error。台帳は変わらない。テスト済み: `ana/wire_tls_test.cpp` |
| 知らない鍵 | 接続を断る |
