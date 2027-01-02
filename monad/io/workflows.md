# ワークフロー (`workflows`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

どの仕事を、だれがどの順でするかの一覧です。作る所と直す所は、今の画面で開きます。

開く所: `/ui#workflows`。Cc の画面でだけ開ける

必須パーツ:

- `workflow-list`: 動かせる版が無い物や、直す所がある物を見つけます。

## 読む

### `ana.workflows`

画面で作ったワークフローの一覧と、自分ができること。段は `read`。使うパーツ: `workflow-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `workflows` | 並び | 必ず |
| `workflows[].active` | 整数 | 必ず |
| `workflows[].group` | 文字 | 必ず |
| `workflows[].nextAt` | ISO 8601 の時刻 | 無い時がある |
| `workflows[].notices` | 並び | 無い時がある |
| `workflows[].notices[].path` | 文字 | 無い時がある |
| `workflows[].problems` | 並び | 無い時がある |
| `workflows[].problems[].path` | 文字 | 無い時がある |
| `workflows[].project` | 文字 | 必ず |
| `workflows[].scheduleNote` | 文字 | 無い時がある |
| `workflows[].startable` | 真偽 | 無い時がある |
| `workflows[].steps[].agent` | 文字 | 無い時がある |
| `workflows[].steps[].asks` | 文字 | 無い時がある |
| `workflows[].steps[].id` | 文字 | 必ず |
| `workflows[].steps[].role` | 文字 | 無い時がある |
| `workflows[].title` | 文字 | 必ず |
| `workflows[].uid` | 文字 | 必ず |

1 件も無い時: 「ワークフローはまだありません。」、「工程はありません。」

### `ana.flows`

動かせるフローと、始められない理由。段は `read`。使うパーツ: `flow-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `flows[].byPerson` | 真偽 | 必ず |
| `flows[].bySchedule` | 真偽 | 必ず |
| `flows[].flow` | 文字 | 必ず |
| `flows[].projects[].problems` | 文字の並び | 必ず |
| `flows[].projects[].project` | 文字 | 必ず |
| `flows[].projects[].startable` | 真偽 | 必ず |
| `flows[].steps[].agent` | 文字 | 無い時がある |
| `flows[].steps[].asks` | 文字 | 無い時がある |
| `flows[].steps[].id` | 文字 | 必ず |
| `flows[].steps[].role` | 文字 | 無い時がある |

1 件も無い時: 「フローはありません。」、「始められるプロジェクトはありません。」、「工程はありません。」

## 移る先

`#operations`、`#workflow`、`/ana/workflows`
