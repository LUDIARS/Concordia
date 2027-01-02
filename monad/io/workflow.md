# ワークフロー 1 件 (`workflow`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#workflow`。Cc の画面でだけ開ける

受け取る値 (`#workflow?名前=値`): `uid`

必須パーツ:

- `workflow-detail`: 動かす版を決めて、1 件始めます。
- `operation-runs`: この仕事の、これまでの実行を見ます。

## 読む

### `ana.workflow`

ワークフロー 1 件の版。段は `read`。使うパーツ: `workflow-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `uid` | 文字、48 文字まで | 必須 | `{$props.uid}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `versions[].digest` | 文字 | 必ず |
| `versions[].flow.states[].ask` | 文字 | 無い時がある |
| `versions[].flow.states[].end` | 文字 | 無い時がある |
| `versions[].flow.states[].id` | 文字 | 必ず |
| `versions[].rev` | 整数 | 必ず |
| `workflow.active` | 整数 | 必ず |
| `workflow.activeDigest` | 文字 | 無い時がある |
| `workflow.canPublish` | 真偽 | 必ず |
| `workflow.canStart` | 真偽 | 必ず |
| `workflow.group` | 文字 | 必ず |
| `workflow.notices` | 並び | 無い時がある |
| `workflow.notices[].message` | 文字 | 無い時がある |
| `workflow.notices[].path` | 文字 | 無い時がある |
| `workflow.problems` | 並び | 無い時がある |
| `workflow.problems[].message` | 文字 | 無い時がある |
| `workflow.problems[].path` | 文字 | 無い時がある |
| `workflow.project` | 文字 | 必ず |
| `workflow.startable` | 真偽 | 無い時がある |
| `workflow.title` | 文字 | 必ず |

断り:

- `workflow_not_found`: このワークフローは見つかりません。

### `ana.runs`

運営エンジンの実行の一覧。進行中の物は、件数の上限で落ちない。段は `read`。使うパーツ: `operation-runs`、`workflow-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `limit` | 整数、1 から 200 | 任意 | `100` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `runs` | 並び | 必ず |
| `runs[].finishedAt` | ISO 8601 の時刻 | 無い時がある |
| `runs[].flow` | 文字 | 必ず |
| `runs[].id` | 文字 | 必ず |
| `runs[].needsPerson` | 真偽 | 必ず |
| `runs[].stalled` | 真偽 | 必ず |
| `runs[].status` | `running` `waiting_person` `blocked` `paused` `cancelling` `completed` `failed` `cancelled` `timed_out` | 必ず |
| `runs[].unsure` | 真偽 | 必ず |
| `runs[].updatedAt` | ISO 8601 の時刻 | 必ず |
| `runs[].why` | 文字 | 無い時がある |

1 件も無い時: 「止まっている物はありません。」、「進んでいる物はありません。」、「終わった物はまだありません。」

## 行う

### `ana.start`

フローを 1 件始める。段は `human`。行う前に確かめる。使うパーツ: `workflow-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `title` | 文字、80 文字まで | 任意 | 入力欄「この実行の名前」 |
| `entity` | 文字、96 文字まで | 任意 | 入力欄「対象」 |
| `project` | 文字、96 文字まで | 必須 | `{$reads.one.workflow.project}` |
| `flow` | 文字、48 文字まで | 必須 | `{$props.uid}` |
| `flowDigest` | 文字、64 文字まで | 任意 | `{$reads.one.workflow.activeDigest}` |
| `startKey` | 文字、96 文字まで | 必須 | `start-{$reads.runs.runs.0.id\|or:none}-{$reads.runs.runs\|count}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `existing` | 真偽 | 必ず |
| `run.id` | 文字 | 必ず |

断り:

- `forbidden`: これを見る、または行う役割がありません。

### `ana.stop`

ワークフローの新しい実行を受けなくする。進行中の実行は続く。段は `human`。行う前に確かめる。使うパーツ: `workflow-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `uid` | 文字、48 文字まで | 必須 | `{$props.uid}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `workflow_not_found`: このワークフローは見つかりません。
- `forbidden`: これを見る、または行う役割がありません。

### `ana.activate`

ワークフローの版を、動かせる版にする。段は `human`。行う前に確かめる。使うパーツ: `workflow-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `uid` | 文字、48 文字まで | 必須 | `{$props.uid}` |
| `rev` | 整数、1 から 1000000000 | 必須 | `{rev}` |
| `digest` | 文字、64 文字まで | 必須 | `{digest}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `workflow_not_found`: このワークフローは見つかりません。
- `forbidden`: これを見る、または行う役割がありません。

## 移る先

`#operation-run`、`#workflows`、`/ana/workflows`
