# 案件 (`director`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

目標ごとに、工程がどこまで進んだかを見ます。ここから工程は動かせません。

開く所: `/ui#director`

必須パーツ:

- `case-blocked`: どの工程が何で止まっているかを、先に見ます。
- `case-list`: 案件ごとの進み方を見比べます。

## 読む

### `cases.list`

Director の案件と状態。段は `read`。使うパーツ: `case-blocked`、`case-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `limit` | 整数、1 から 200 | 任意 | `200` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `cases` | 並び | 必ず |
| `cases[].case` | 組 | 必ず |
| `cases[].case.goal` | 文字 | 必ず |
| `cases[].case.id` | 文字 | 必ず |
| `cases[].case.project` | 文字 | 必ず |
| `cases[].case.title` | 文字 | 必ず |
| `cases[].case.updated_at` | 時刻 (ミリ秒) | 必ず |
| `cases[].steps[].blocked_reason` | `run-missing` `run-failed` `human-decision` `internal-note` `not-recorded` (空あり) | 必ず |
| `cases[].steps[].id` | 文字 | 必ず |
| `cases[].steps[].kind` | `plan` `decompose` `delegate` `implement` `review` `confirm` `complete` | 必ず |
| `cases[].steps[].sequence` | 整数 | 必ず |
| `cases[].steps[].status` | `pending` `active` `blocked` `completed` `cancelled` | 必ず |
| `cases[].steps[].title` | 文字 | 必ず |

1 件も無い時: 「止まっている工程はありません。」、「案件はまだありません。」、「工程はまだありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `director_unavailable`: この Cc では、案件の記録を使えません。

## 移る先

`#director-case`
