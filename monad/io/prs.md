# PR の列 (`prs`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開いている PR の全部です。セッションから出していない PR も入ります。

開く所: `/ui#prs`

必須パーツ:

- `pr-queue`: マージできる物と、直しを待っている物を分けて見ます。
- `local-pr-list`: Revisor の審査で止まっている物に気づきます。

## 読む

### `prs.local`

Revisor の審査の様子。段は `read`。使うパーツ: `local-pr-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `base_url` | 文字 (空あり) | 必ず |
| `configured` | 真偽 | 必ず |
| `pull_requests[].author` | 文字 | 必ず |
| `pull_requests[].baseRef` | 文字 | 必ず |
| `pull_requests[].checkStatus` | 文字 | 必ず |
| `pull_requests[].draft` | 真偽 | 必ず |
| `pull_requests[].headRef` | 文字 | 必ず |
| `pull_requests[].humanQuestion` | 文字 (空あり) | 必ず |
| `pull_requests[].id` | 文字 | 必ず |
| `pull_requests[].number` | 数 | 必ず |
| `pull_requests[].reasons` | 文字の並び | 必ず |
| `pull_requests[].repository` | 文字 | 必ず |
| `pull_requests[].status` | 文字 | 必ず |
| `pull_requests[].title` | 文字 | 必ず |
| `pull_requests[].updatedAt` | ISO 8601 の時刻 | 必ず |

1 件も無い時: 「審査中の PR はありません。」、「ありません。」

Revisor を読めない時も 200 で、base_url が空になる。元の口が返す文 (error) は、画面の口が行えた答えから外すので届かない。

### `prs.queue`

PR の列と、次にすること。段は `read`。使うパーツ: `pr-queue`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `counts` | 組 | 必ず |
| `counts.in_progress` | 整数 | 必ず |
| `counts.merged_recent` | 整数 | 必ず |
| `counts.needs_review` | 整数 | 必ず |
| `counts.ready` | 整数 | 必ず |
| `counts.total_active` | 整数 | 必ず |
| `grouped` | 組 | 必ず |
| `grouped.in_progress` | 並び | 必ず |
| `grouped.in_progress[].author_session_id` | 文字 (空あり) | 必ず |
| `grouped.in_progress[].ci_status` | `unknown` `pending` `success` `failure` | 必ず |
| `grouped.in_progress[].id` | 整数 | 必ず |
| `grouped.in_progress[].number` | 整数 | 必ず |
| `grouped.in_progress[].persona_name` | 文字 (空あり) | 必ず |
| `grouped.in_progress[].repo_origin` | 文字 | 必ず |
| `grouped.in_progress[].review_state` | `none` `needs_review` `reviewing` `approved` `changes_requested` | 必ず |
| `grouped.in_progress[].state` | `draft` `open` `merged` `closed` | 必ず |
| `grouped.in_progress[].title` | 文字 | 必ず |
| `grouped.in_progress[].updated_at` | 時刻 (秒) | 必ず |
| `grouped.in_progress[].url` | 文字 (空あり) | 必ず |
| `grouped.merged_recent` | 並び | 必ず |
| `grouped.merged_recent[].author_session_id` | 文字 (空あり) | 必ず |
| `grouped.merged_recent[].ci_status` | `unknown` `pending` `success` `failure` | 必ず |
| `grouped.merged_recent[].id` | 整数 | 必ず |
| `grouped.merged_recent[].number` | 整数 | 必ず |
| `grouped.merged_recent[].persona_name` | 文字 (空あり) | 必ず |
| `grouped.merged_recent[].repo_origin` | 文字 | 必ず |
| `grouped.merged_recent[].review_state` | `none` `needs_review` `reviewing` `approved` `changes_requested` | 必ず |
| `grouped.merged_recent[].state` | `draft` `open` `merged` `closed` | 必ず |
| `grouped.merged_recent[].title` | 文字 | 必ず |
| `grouped.merged_recent[].updated_at` | 時刻 (秒) | 必ず |
| `grouped.merged_recent[].url` | 文字 (空あり) | 必ず |
| `grouped.needs_review` | 並び | 必ず |
| `grouped.needs_review[].author_session_id` | 文字 (空あり) | 必ず |
| `grouped.needs_review[].ci_status` | `unknown` `pending` `success` `failure` | 必ず |
| `grouped.needs_review[].id` | 整数 | 必ず |
| `grouped.needs_review[].number` | 整数 | 必ず |
| `grouped.needs_review[].persona_name` | 文字 (空あり) | 必ず |
| `grouped.needs_review[].repo_origin` | 文字 | 必ず |
| `grouped.needs_review[].review_state` | `none` `needs_review` `reviewing` `approved` `changes_requested` | 必ず |
| `grouped.needs_review[].state` | `draft` `open` `merged` `closed` | 必ず |
| `grouped.needs_review[].title` | 文字 | 必ず |
| `grouped.needs_review[].updated_at` | 時刻 (秒) | 必ず |
| `grouped.needs_review[].url` | 文字 (空あり) | 必ず |
| `grouped.ready` | 並び | 必ず |
| `grouped.ready[].author_session_id` | 文字 (空あり) | 必ず |
| `grouped.ready[].ci_status` | `unknown` `pending` `success` `failure` | 必ず |
| `grouped.ready[].id` | 整数 | 必ず |
| `grouped.ready[].number` | 整数 | 必ず |
| `grouped.ready[].persona_name` | 文字 (空あり) | 必ず |
| `grouped.ready[].repo_origin` | 文字 | 必ず |
| `grouped.ready[].review_state` | `none` `needs_review` `reviewing` `approved` `changes_requested` | 必ず |
| `grouped.ready[].state` | `draft` `open` `merged` `closed` | 必ず |
| `grouped.ready[].title` | 文字 | 必ず |
| `grouped.ready[].updated_at` | 時刻 (秒) | 必ず |
| `grouped.ready[].url` | 文字 (空あり) | 必ず |

断り:

- `pr_records_unavailable`: この Cc は PR を記録していません。
