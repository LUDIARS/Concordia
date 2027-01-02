# バグの報告 (`bounty`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

受け付けたバグの報告と、AI の仕分けの結果です。

開く所: `/ui#bounty`。Cc の画面でだけ開ける

必須パーツ:

- `bounty-list`: どの報告が手を待っているかを見ます。
- `bounty-key`: Cocoiru からの報告を受けられるかを確かめます。

## 読む

### `bounty.reports`

バグ報告の一覧。原文は入らない。段は `read`。使うパーツ: `bounty-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `status` | `received` `needs_info` `rejected` `duplicate` `accepted` `fix_pending` `fixing` `fix_submitted` `deployed` `withdrawn` | 任意 | `{$state.status}` |
| `project` | 文字、64 文字まで | 任意 | `{$state.project}` |
| `company` | 文字、120 文字まで | 任意 | `{$state.company}` |
| `event` | 文字、100 文字まで | 任意 | `{$state.event}` |
| `limit` | 整数、1 から 100 | 任意 | `50` |
| `offset` | 整数、0 から 1000000000 | 任意 | `{$state.from\|num}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `hotfix_daily_limit` | 整数 | 必ず |
| `reports` | 並び | 必ず |
| `reports[].actio_task_error` | 文字 (空あり) | 必ず |
| `reports[].actio_task_ref` | 文字 (空あり) | 必ず |
| `reports[].company` | 文字 (空あり) | 必ず |
| `reports[].deployed_at` | 時刻 (ミリ秒) (空あり) | 必ず |
| `reports[].event_id` | 文字 (空あり) | 必ず |
| `reports[].fix_pr` | 文字 (空あり) | 必ず |
| `reports[].id` | 文字 | 必ず |
| `reports[].needs_attention` | 文字 (空あり) | 必ず |
| `reports[].project` | 文字 (空あり) | 必ず |
| `reports[].public_title` | 文字 (空あり) | 必ず |
| `reports[].received_at` | 時刻 (ミリ秒) | 必ず |
| `reports[].recipient` | 文字 (空あり) | 必ず |
| `reports[].reporter` | 文字 | 必ず |
| `reports[].severity` | `s1` `s2` `s3` `s4` (空あり) | 必ず |
| `reports[].status` | `received` `needs_info` `rejected` `duplicate` `accepted` `fix_pending` `fixing` `fix_submitted` `deployed` `withdrawn` | 必ず |
| `total` | 整数 | 必ず |

1 件も無い時: 「当たる報告はありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `bounty_unavailable`: この Cc では、バグ報告の台帳を読めません。

### `subsidiaries.list`

子会社と本社内の窓口の一覧。トークンは、あるかどうかだけ。段は `read`。使うパーツ: `bounty-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `subsidiaries` | 並び | 必ず |
| `subsidiaries[].display_name` | 文字 | 必ず |
| `subsidiaries[].id` | 文字 | 必ず |
| `subsidiaries[].name` | 文字 | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。

### `bounty.events`

バグ報告の企画の一覧。段は `read`。使うパーツ: `bounty-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `events` | 並び | 必ず |
| `events[].id` | 文字 | 必ず |
| `events[].title` | 文字 | 必ず |

1 件も無い時: 「企画は見つかりません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `bounty_unavailable`: この Cc では、バグ報告の台帳を読めません。

### `bounty.key`

Cocoiru の鍵が設定済みか。値は出ない。段は `read`。使うパーツ: `bounty-key`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `configured` | 真偽 | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `bounty_unavailable`: この Cc では、バグ報告の台帳を読めません。

## 移る先

`#bounty-events`、`#bounty-report`、`/bounty`
