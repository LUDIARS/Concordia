# 依頼窓口 (`desk`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

ここで頼んだ作業は、台帳を通って、受け手の Nexus が始めます。

開く所: `/ui#desk`。Cc の画面でだけ開ける

必須パーツ:

- `desk-submit`: AI に作業を頼みます。
- `desk-list`: 頼んだ作業が、どこまで進んだかを見ます。

## 読む

### `desk.list`

依頼窓口の依頼 (新しい順)段は `read`。使うパーツ: `desk-list`、`desk-submit`、`desk-submit-for`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `limit` | 整数、1 から 200 | 任意 | `50` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `requests[].delivery` | 文字 (空あり) | 必ず |
| `requests[].id` | 文字 | 必ず |
| `requests[].open_cards` | 整数 | 必ず |
| `requests[].project_code` | 文字 (空あり) | 必ず |
| `requests[].routing_issue` | `project` `launch` `delivery` (空あり) | 必ず |
| `requests[].state` | `accepted` `launching` `launch_unknown` `running` `finished` `launch_failed` | 必ず |
| `requests[].task_reference` | 文字 (空あり) | 必ず |

1 件も無い時: 「まだ依頼はありません。」

## 行う

### `desk.submit`

依頼窓口へ依頼を出す (外からの依頼として扱う)段は `write`。行う前に確かめる。使うパーツ: `desk-submit`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `body` | 文字、16000 文字まで | 必須 | 入力欄「頼む内容」 |
| `provider` | `claude` `codex` | 任意 | 入力欄「使う AI」 |
| `client_request_id` | 文字、100 文字まで | 必須 | `ui-{$reads.desk.requests.0.id\|or:first-request}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `existing` | 真偽 | 必ず |
| `request.id` | 文字 | 必ず |

断り:

- `desk_disabled`: 依頼窓口は止まっています。
- `request_key_reused`: ほかの依頼が先に届きました。一覧が新しくなってから、もう一度送ってください。

### `desk.submit-for`

対象のプロジェクトを決めて、依頼窓口へ依頼を出す。段は `human`。行う前に確かめる。使うパーツ: `desk-submit-for`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `project` | 文字、100 文字まで | 必須 | 入力欄「対象のプロジェクトの略号か名前」 |
| `body` | 文字、16000 文字まで | 必須 | 入力欄「頼む内容」 |
| `provider` | `claude` `codex` | 任意 | 入力欄「使う AI」 |
| `client_request_id` | 文字、100 文字まで | 必須 | `ui-{$reads.desk.requests.0.id\|or:first-request}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `existing` | 真偽 | 必ず |
| `request.id` | 文字 | 必ず |

断り:

- `desk_disabled`: 依頼窓口は止まっています。
- `request_key_reused`: ほかの依頼が先に届きました。一覧が新しくなってから、もう一度送ってください。

## 移る先

`#chores`、`#desk-request`
