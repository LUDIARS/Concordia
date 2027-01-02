# 運営 (`operations`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

運営エンジンが進めている仕事と、人の答えを待っている所です。答えられるのは、役割を持つ人だけです。

開く所: `/ui#operations`。Cc の画面でだけ開ける

必須パーツ:

- `operation-decisions`: 自分が答える判断を、期限の早い順に片づけます。
- `operation-runs`: 人の手が要る所で止まっている仕事を見つけます。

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

### `ana.runs`

運営エンジンの実行の一覧。進行中の物は、件数の上限で落ちない。段は `read`。使うパーツ: `operation-runs`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `limit` | 整数、1 から 200 | 任意 | `100` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `runs[].finishedAt` | ISO 8601 の時刻 | 無い時がある |
| `runs[].flow` | 文字 | 必ず |
| `runs[].flowSummary` | 文字 | 必ず |
| `runs[].id` | 文字 | 必ず |
| `runs[].needsPerson` | 真偽 | 必ず |
| `runs[].next` | 文字 | 無い時がある |
| `runs[].project` | 文字 | 必ず |
| `runs[].stalled` | 真偽 | 必ず |
| `runs[].stateText` | 文字 | 必ず |
| `runs[].status` | `running` `waiting_person` `blocked` `paused` `cancelling` `completed` `failed` `cancelled` `timed_out` | 必ず |
| `runs[].statusText` | 文字 | 必ず |
| `runs[].title` | 文字 | 必ず |
| `runs[].unsure` | 真偽 | 必ず |
| `runs[].updatedAt` | ISO 8601 の時刻 | 必ず |
| `runs[].why` | 文字 | 無い時がある |

1 件も無い時: 「止まっている物はありません。」、「進んでいる物はありません。」、「終わった物はまだありません。」

### `ana.metrics`

実行・依頼・判断の数。段は `read`。使うパーツ: `operation-figures`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `sinceHours` | 整数、1 から 2160 | 任意 | `168` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `decisions.allowed` | 整数 | 必ず |
| `decisions.denied` | 整数 | 必ず |
| `decisions.expired` | 整数 | 必ず |
| `personWait.count` | 整数 | 必ず |
| `personWait.maxMs` | 整数 | 無い時がある |
| `personWait.medianMs` | 整数 | 無い時がある |
| `processing.count` | 整数 | 必ず |
| `processing.maxMs` | 整数 | 無い時がある |
| `processing.medianMs` | 整数 | 無い時がある |
| `requests.notAccepted` | 整数 | 必ず |
| `requests.queries` | 整数 | 必ず |
| `requests.reissued` | 整数 | 必ず |
| `requests.retried` | 整数 | 必ず |
| `results.cancelled` | 整数 | 必ず |
| `results.failed` | 整数 | 必ず |
| `results.succeeded` | 整数 | 必ず |
| `results.timedOut` | 整数 | 必ず |
| `runs.cancelled` | 整数 | 必ず |
| `runs.completed` | 整数 | 必ず |
| `runs.failed` | 整数 | 必ず |
| `runs.started` | 整数 | 必ず |
| `runs.timedOut` | 整数 | 必ず |

### `ana.services`

運営エンジンが頼める相手と、その機能。段は `read`。使うパーツ: `operation-services`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `services[].actions[].allowed` | 真偽 | 無い時がある |
| `services[].actions[].needsApproval` | 真偽 | 無い時がある |
| `services[].actions[].needsPerson` | 真偽 | 無い時がある |
| `services[].actions[].subject` | 文字 | 無い時がある |
| `services[].actions[].summary` | 文字 | 無い時がある |
| `services[].actions[].version` | 文字 | 無い時がある |
| `services[].actions[].writes` | 真偽 | 無い時がある |
| `services[].allowedProjects` | 文字の並び | 必ず |
| `services[].approvedWrites` | 真偽 | 必ず |
| `services[].note` | 文字 | 無い時がある |
| `services[].problem` | 文字 | 無い時がある |
| `services[].ready` | 真偽 | 必ず |
| `services[].service` | 文字 | 必ず |
| `services[].summary` | 文字 | 無い時がある |

1 件も無い時: 「登録した相手はありません。」、「許している機能はありません。」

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

## 移る先

`#operation-board`、`#operation-reply`、`#operation-run`、`#session-run`、`#workflows`
