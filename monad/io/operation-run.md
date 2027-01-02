# 実行 1 件 (`operation-run`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#operation-run`。Cc の画面でだけ開ける

受け取る値 (`#operation-run?名前=値`): `id`

必須パーツ:

- `operation-run-detail`: どの工程で、なぜ止まっているかを見ます。
- `operation-decisions`: この実行が待っている判断に答えます。

## 読む

### `ana.decisions`

答えを待っている判断。段は `read`。使うパーツ: `operation-decisions`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `decisions[].canAnswer` | 真偽 | 必ず |
| `decisions[].command` | 文字 | 必ず |
| `decisions[].expiresAt` | ISO 8601 の時刻 | 必ず |
| `decisions[].id` | 文字 | 必ず |
| `decisions[].project` | 文字 | 必ず |
| `decisions[].reason` | 文字 | 必ず |
| `decisions[].request` | 並び | 無い時がある |
| `decisions[].request[].answerOf` | 文字 | 無い時がある |
| `decisions[].request[].name` | 文字 | 無い時がある |
| `decisions[].request[].readable` | 真偽 | 無い時がある |
| `decisions[].request[].replyOf` | 文字 | 無い時がある |
| `decisions[].request[].value` | 文字 | 無い時がある |
| `decisions[].rev` | 整数 | 必ず |
| `decisions[].role` | 文字 | 必ず |
| `decisions[].run` | 文字 | 必ず |
| `decisions[].target` | 文字 | 無い時がある |
| `decisions[].then` | 組 | 無い時がある |
| `decisions[].then.allow` | 文字 | 無い時がある |
| `decisions[].then.deny` | 文字 | 無い時がある |
| `decisions[].then.expire` | 文字 | 無い時がある |
| `decisions[].title` | 文字 | 必ず |
| `viewer.verified` | 真偽 | 必ず |

1 件も無い時: 「あなたの答えを待っている物はありません。」、「ありません。」

### `ana.run`

実行 1 件の工程・頼んだこと・判断・履歴。段は `read`。使うパーツ: `operation-run-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、96 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `canReplay` | 真偽 | 必ず |
| `cancel.text` | 文字 | 無い時がある |
| `historyCut` | 真偽 | 必ず |
| `history[].kind` | 文字 | 必ず |
| `kicks[].agentSummary` | 文字 | 無い時がある |
| `kicks[].agentUnknown` | 文字 | 無い時がある |
| `kicks[].agentUrl` | 文字 | 無い時がある |
| `kicks[].answerPlace` | 文字 | 無い時がある |
| `kicks[].attempt` | 整数 | 必ず |
| `kicks[].effectText` | 文字 | 無い時がある |
| `kicks[].error` | 文字 | 無い時がある |
| `kicks[].finishedAt` | ISO 8601 の時刻 | 無い時がある |
| `kicks[].id` | 文字 | 必ず |
| `kicks[].outcome` | 文字 | 無い時がある |
| `kicks[].refused` | 文字 | 無い時がある |
| `kicks[].replyOf` | 文字 | 無い時がある |
| `kicks[].request` | 文字 | 無い時がある |
| `outputs[].name` | 文字 | 必ず |
| `publication` | 組 | 無い時がある |
| `publication.complete` | 真偽 | 無い時がある |
| `publication.gaps[].code` | 文字 | 無い時がある |
| `run.createdAt` | ISO 8601 の時刻 | 必ず |
| `run.finishedAt` | ISO 8601 の時刻 | 無い時がある |
| `run.flowRev` | 整数 | 必ず |
| `run.flowSummary` | 文字 | 必ず |
| `run.id` | 文字 | 必ず |
| `run.message` | 文字 | 無い時がある |
| `run.needsPerson` | 真偽 | 必ず |
| `run.next` | 文字 | 無い時がある |
| `run.project` | 文字 | 必ず |
| `run.reason` | 文字 | 無い時がある |
| `run.replayOf` | 文字 | 無い時がある |
| `run.stalled` | 真偽 | 必ず |
| `run.startedBy` | 文字 | 必ず |
| `run.stateText` | 文字 | 必ず |
| `run.status` | `running` `waiting_person` `blocked` `paused` `cancelling` `completed` `failed` `cancelled` `timed_out` | 必ず |
| `run.statusText` | 文字 | 必ず |
| `run.title` | 文字 | 必ず |
| `run.unsure` | 真偽 | 必ず |
| `run.why` | 文字 | 無い時がある |
| `steps[].current` | 真偽 | 必ず |
| `steps[].end` | 真偽 | 必ず |
| `steps[].id` | 文字 | 必ず |
| `steps[].visits` | 整数 | 必ず |
| `trace[].below` | 並び | 無い時がある |
| `trace[].below[].error` | 形の決まらない値 | 無い時がある |
| `trace[].below[].observed` | 真偽 | 無い時がある |
| `trace[].below[].operation` | 文字 | 無い時がある |
| `trace[].below[].redacted` | 真偽 | 無い時がある |
| `trace[].chainState` | 文字 | 無い時がある |
| `trace[].error` | 形の決まらない値 | 無い時がある |
| `trace[].observed` | 真偽 | 無い時がある |
| `trace[].operation` | 文字 | 必ず |

1 件も無い時: 「返した値はありません。」、「まだ何も頼んでいません。」、「履歴はありません。」、「まだ呼び出しはありません。」

断り:

- `run_not_found`: この実行は見つかりません。

### `ana.runs`

運営エンジンの実行の一覧。進行中の物は、件数の上限で落ちない。段は `read`。使うパーツ: `operation-run-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `limit` | 整数、1 から 200 | 任意 | `100` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `runs` | 並び | 必ず |
| `runs[].id` | 文字 | 必ず |

## 行う

### `ana.answer`

判断に答える。段は `human`。行う前に確かめる。使うパーツ: `operation-decision`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、96 文字まで | 必須 | `{$props.decision.id}` |
| `rev` | 整数、1 から 1000000000 | 必須 | `{$props.decision.rev}` |
| `choice` | `allow` `deny` `hold` `request-cancel` | 必須 | `allow`、`deny`、`hold`、`request-cancel` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `message` | 文字 | 必ず |

### `ana.recheck`

止まっている実行の条件を確かめ直す。段は `human`。使うパーツ: `operation-run-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、96 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `run_not_found`: この実行は見つかりません。
- `forbidden`: これを見る、または行う役割がありません。

### `ana.reauthenticate`

始めた本人が認証し直したので続ける。段は `human`。使うパーツ: `operation-run-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、96 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `run_not_found`: この実行は見つかりません。
- `forbidden`: これを見る、または行う役割がありません。

### `ana.resume`

一時停止した実行を再開する。段は `human`。使うパーツ: `operation-run-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、96 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `run_not_found`: この実行は見つかりません。
- `forbidden`: これを見る、または行う役割がありません。

### `ana.pause`

実行を一時停止する。段は `human`。使うパーツ: `operation-run-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、96 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `run_not_found`: この実行は見つかりません。
- `forbidden`: これを見る、または行う役割がありません。

### `ana.cancel`

実行の取消を頼む。止まったと確かめられるまで取消にはならない。段は `human`。行う前に確かめる。使うパーツ: `operation-run-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、96 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `run_not_found`: この実行は見つかりません。
- `forbidden`: これを見る、または行う役割がありません。

### `ana.again`

終わった実行を、同じ版と同じ入力でもう一度始める。段は `human`。行う前に確かめる。使うパーツ: `operation-run-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、96 文字まで | 必須 | `{$props.id}` |
| `startKey` | 文字、96 文字まで | 必須 | `again-{$reads.runs.runs.0.id\|or:none}-{$reads.runs.runs\|count}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `existing` | 真偽 | 必ず |
| `run.id` | 文字 | 必ず |

断り:

- `run_not_found`: この実行は見つかりません。
- `forbidden`: これを見る、または行う役割がありません。

## 移る先

`#operation-reply`、`#operation-run`、`#operations`、`#session-run`
