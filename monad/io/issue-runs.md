# Issue から始めた作業 (`issue-runs`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

GitHub の Issue にラベルが付くと始まる作業です。信頼する人の一覧に無い人の Issue は、承認するまで始まりません。

開く所: `/ui#issue-runs`

必須パーツ:

- `issue-run-list`: 知らない人の Issue を、人が見てから始めます。

## 読む

### `issues.list`

GitHub の Issue から始めた作業。段は `read`。使うパーツ: `issue-run-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `limit` | 整数、1 から 500 | 任意 | `100` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `runs[].actor` | 文字 | 必ず |
| `runs[].created_at` | 時刻 (ミリ秒) | 必ず |
| `runs[].detail` | 文字 (空あり) | 必ず |
| `runs[].github_pr_url` | 文字 (空あり) | 必ず |
| `runs[].id` | 文字 | 必ず |
| `runs[].issue_author` | 文字 | 必ず |
| `runs[].issue_number` | 整数 | 必ず |
| `runs[].issue_title` | 文字 | 必ず |
| `runs[].issue_url` | 文字 | 必ず |
| `runs[].label` | 文字 | 必ず |
| `runs[].repo_origin` | 文字 | 必ず |
| `runs[].status` | `queued` `ready` `dispatching` `dispatch_unknown` `awaiting_approval` `running` `pr_submitted` `review_passed` `published` `skipped` `failed` | 必ず |

1 件も無い時: 「当たる作業はありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `github_issue_runs_unavailable`: この Cc では、Issue の作業の記録を使えません。

## 行う

### `issues.approve`

Issue の作業を承認する。段は `human`。行う前に確かめる。使うパーツ: `issue-run-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `admin_token_not_configured`: この Cc には管理トークンが設定されていないので、変えられません。
- `admin_token_mismatch`: 管理トークンが違います。
- `github_issue_runs_disabled`: この Cc は、Issue から作業を始める機能を動かしていません。
- `workflow_disabled`: この Cc では、この機能を切っています。
- `not_found`: 見つかりません。
- `run_not_awaiting_approval`: この作業は、もう承認待ちではありません。
- `project_opted_out`: このプロジェクトは、Issue から作業を始める対象から外れています。

### `issues.reject`

Issue の作業を却下する。段は `human`。行う前に確かめる。使うパーツ: `issue-run-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `reason` | 文字、2000 文字まで | 必須 | 入力欄「却下のわけ」 |
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `admin_token_not_configured`: この Cc には管理トークンが設定されていないので、変えられません。
- `admin_token_mismatch`: 管理トークンが違います。
- `github_issue_runs_disabled`: この Cc は、Issue から作業を始める機能を動かしていません。
- `workflow_disabled`: この Cc では、この機能を切っています。
- `not_found`: 見つかりません。
- `run_not_awaiting_approval`: この作業は、もう承認待ちではありません。

### `issues.retry`

Issue の作業をやり直す。段は `human`。行う前に確かめる。使うパーツ: `issue-run-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `requeued` | 組 (空あり) | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `admin_token_not_configured`: この Cc には管理トークンが設定されていないので、変えられません。
- `admin_token_mismatch`: 管理トークンが違います。
- `github_issue_runs_disabled`: この Cc は、Issue から作業を始める機能を動かしていません。
- `workflow_disabled`: この Cc では、この機能を切っています。
- `not_found`: 見つかりません。
- `run_in_progress`: まだ動いている作業なので、やり直せません。

## 移る先

`/settings`
