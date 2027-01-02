# AI の制止の記録 (`guard-log`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

AI の操作が、決まりの関所をどう通ったかの記録です。各自の Nexus から届いた分だけが出ます。

開く所: `/ui#guard-log`

必須パーツ:

- `guard-log-list`: 制止が本当に働いたかを、1 件ずつ確かめます。

## 読む

### `hooks.list`

フックの記録。段は `read`。使うパーツ: `guard-log-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `decision` | `allow` `deny` `warn` | 任意 | `{$state.decision}` |
| `event` | `inject` `gate` `block` `start_prompt` `override` | 任意 | `{$state.event}` |
| `limit` | 整数、1 から 1000 | 任意 | `100` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `audit[].action` | 文字 | 必ず |
| `audit[].created_at` | 時刻 (ミリ秒) | 必ず |
| `audit[].decision` | `allow` `deny` `warn` | 必ず |
| `audit[].event` | `inject` `gate` `block` `start_prompt` `override` | 必ず |
| `audit[].id` | 文字 | 必ず |
| `audit[].project` | 文字 | 必ず |
| `audit[].reason` | 文字 | 必ず |
| `audit[].rule` | 文字 | 必ず |
| `audit[].site_id` | 文字 | 必ず |
| `audit[].tool` | 文字 | 必ず |
| `summary[].count` | 整数 | 必ず |
| `summary[].decision` | `allow` `deny` `warn` | 必ず |

1 件も無い時: 「記録がまだありません。」、「当たる記録はありません。」

断り:

- `nexus_hook_log_unavailable`: この Cc では、AI の制止の記録を読めません。
