---
id: CC-STATE-MIRROR
title: 子から受けた状態の写し (C++ 版)
type: feature
service: concordia
domain: state-mirror
status: draft
---

# 子から受けた状態の写し (C++ 版)

> 所属ドメイン: [`state-mirror`](../domains/state-mirror.domain.json)

管制を別の PC に移すと、本社の PC のサービスを直に読めなくなる。本社に残る子 (`concordia-worker`) が読んで送り、管制は**最新の写し**と**見た時刻**だけを持つ。
価値は UX-CC-W3 (終わったこと、通ったこと、マージしたことを取り違えない) と UX-CC-W5 (中断しても安全に続けられる)。

今あるのは、子自身の様子、Nexus が申告した能力、Revisor の PR を、子から管制の写しまで通した所まで。**既定は両側とも切。** 写しは `GET /v1/admin/service-states` で読む ([審査の取り次ぎ](review-relay.md) 第 5 章)。画面はまだ無い。
管制は `CONCORDIA_STATE_MIRROR_DB_PATH` (本体とは別の DB の絶対パス) を書いた時だけ受け、無ければ 503 `state_not_kept` と答える。子の設定は [ワーカー](execution-worker.md) 第 4・6 章。
ハーネスの判定の記録は含まない。

## 1. 変えない決まり

- 正本は各サービスにある。写しから、承認・実行・マージ・再起動は起きない。
- 状態は最新だけでよい。1 件も失えない記録 (ハーネスの判定) は、ここを通さない。
- 「そろっているか」と「新しいか」と「審査の結果」を、別の欄にする。どれか 1 つで、ほかを言い換えない。
- 写しは「正式合格」を作らない。Revisor の判定と、その審査の版と、今の版をそのまま置く。

## 2. 役割

| 部品 | すること | しないこと |
|---|---|---|
| `revisor_reporter` (子) | 変わるまで待つ、読む、決めた項目だけの封筒にする、受けたと言われるまで同じ物を送る | 控えを残す。別の糸を持つ。サービスを変える |
| `list_reporter` (子) | 手元で全部を読める短い一覧の、変わった分と消えた物を送る | 同上 |
| `outbox` (子) | 2 つの送る側が使う。番号を付け、受けたと言われるまで同じ封筒を持つ | |
| `envelope` | 封筒の形を確かめる | |
| `mirror` (管制) | 番号を確かめて写しに当てる。取り直しを頼む | 画面、権限、通知 |

どれも、運び方を知らない。`revisor_reporter` は `revisor(操作, params)` と `control(本文)` を、管制は確かめた後の `Sender` と本文を渡される。

## 3. 封筒 (`state.put`)

本文は 256 KiB まで。知らない欄は断る。

| 項目 | 中身 |
|---|---|
| `schemaVersion` | 1 |
| `environmentId`、`workerId`、`generation` | 接続で確かめた相手と同じでなければ断る |
| `source` | `revisor`・`worker` |
| `epoch` | 全部を送り始めるたびに子が作る、推測できない番号 |
| `sequence` | `epoch` の中で 1 から続く番号 |
| `kind` | `snapshot` (全部)、`change` (変わった物)、`confirmed` (聞いて、変わっていなかった) |
| `observedAt` | 正本に聞いた時刻 (UTC) |
| `items` | `subject` (`local-pr/<ID>`・`worker/<名前>`・`capability/<番号>`)、`subjectVersion` (PR の head)、`revision` (PR は `updatedAt`、ほかは変わったか確かめた時刻)、`body` か `removed` |
| `part`、`last` | `snapshot` を分けた番号と、最後の印 |
| `unreadable` | 正本にはあるが、決めた形にできず送れなかった件数。0 なら省く |

`worker/…` と `capability/…` の `body` は [ワーカー](execution-worker.md) 第 6 章の項目。
`local-pr/…` の `body` は、リポジトリ、番号、題、状態、head と base、審査した head、審査の番号、済んだ段、検査の名前・結果・時間、判定の語と点としきい値、理由と助言の件数、
審査の版 (`reviewBasis`) と今の版 (`basisInForce`)。差分、審査の本文、テストの出力、理由の文、作業フォルダは、欄が無いので通らない。
鍵の形をした題は子が null にする。伏せていない物は管制が断る。

答えは `accepted`、`sequence` (続けて受けた所)、`resync`、`reason`。

| 来た物 | 管制がすること | 答え |
|---|---|---|
| 次の番号 | 当てる | `accepted` |
| もう受けた番号で、同じ中身 | 何もしない | `accepted` |
| もう受けた番号で、違う中身 | 上書きせず、食い違いとする | `resync` (`conflict`) |
| 番号が飛んだ | 当てない | `resync` (`gap`) |
| 知らない `epoch` の頭でない物 | 当てない | `resync` (`unknown_epoch`) |
| 閉じた `epoch` | 捨てる | `old_epoch`。取り直しは頼まない |
| 取り直しの部分が続かない | 前の写しのまま | `resync` (`broken_snapshot`) |
| 前より古い世代、ほかの相手 | 当てない | `stale_generation`、`identity` |
| 版の古い 1 件 | その 1 件だけ捨てる | `accepted` |

- 取り直しは、最後の部分まで届いてから 1 回で入れ替える。無くなった対象は、写しから外して 30 日で消す。
- 同じ番号の中身の印は、最近の 256 件だけ持つ。それより前の番号は、同じ物とみなす。
- 管制が起動し直しても、番号が続けば続きから受ける。DB を前の物に戻したら、番号が合わないので取り直しになる。

## 4. 子の動き

1. `state.wait` で位置を受けてから、open の PR と、30 日以内に変わった PR を読み、`snapshot` を送る。
2. 位置が進んだら、最後に見た時刻の 2 秒前から後を読み、中身の違う物だけを `change` で送る。
3. 変わらなければ、30 秒に 1 回 `confirmed` を送る。
4. Revisor が `resync` と答えたら (起動し直した、審査の決まりが変わった)、全部を読み直す。1 時間に 1 回も同じ。消えた PR はここで分かる。
5. 管制に渡せなければ、同じ本文を送り直す。`resync` か断りなら、新しい `epoch` で全部を送る。
6. Revisor から読めない間は、何も送らない。

## 5. 新しさ

`observedAt` だけで決める。届いた時刻、送り直し、子の接続が生きていることでは延ばさない。90 秒を過ぎたら `stale`。
続けて受けられていない間 (`syncing`・`conflict`) も延ばさない。管制の時計より 60 秒を超えて先の時刻は使わず、`clockAhead` とする。

## 6. 番号

`state.wait` は Revisor の仮の番号 `0x080D` で、子は同じ中身を同じ PC だけの HTTP の口で読む ([ワーカー](execution-worker.md) 第 6 章)。`state.put` は [取り次ぎ](session-run-relay.md) の仮の番号 `0x0c12` か、公開の道の `state`。どちらも AIFormat の表に載せる時に決まる。

## 7. 試験

| 試験 | 本物 | 偽物 |
|---|---|---|
| `state_mirror`、`state_mirror_reporter` (CTest) | 封筒、受ける側と SQLite、送る側 | Revisor、時計、接続 |
| `worker.reports`・`chain.run_relay` (CTest) | 様子と能力の報告、写し、子が Revisor を読む HTTP、管制との接続 | Revisor の答え |
| `tests/e2e/session_run_loop.mjs` の `state` (手で動かす) | 管制と子の実行ファイル、写しの DB | Cernere |
| `tests/e2e/state_mirror_revisor.mjs` (手で動かす) | Revisor のサーバー・審査のワーカー・DB・同じ PC だけの読み取りの口、子の読む側、送る側、受ける側と SQLite | 審査の中の解析、子と管制の接続 |
