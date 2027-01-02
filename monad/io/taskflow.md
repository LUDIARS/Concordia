# タスクの流れ (`taskflow`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

Actio のタスクの一覧です。C++ 版では、委託の実行状況・PR・自動テストの結果はまだ入りません。

開く所: `/ui#taskflow`

必須パーツ:

- `task-freshness`: 一覧が古いか、読めていない時に、数をうのみにしません。
- `task-list`: だれが何を持っているかを、組織とプロジェクトで見ます。

## 読む

### `taskflow.overview`

タスクの一覧 (Actio の写し)段は `read`。使うパーツ: `task-counts`、`task-freshness`、`task-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `counts.cancelled` | 整数 | 必ず |
| `counts.ci_failure` | 整数 | 必ず |
| `counts.ci_pending` | 整数 | 必ず |
| `counts.delegated` | 整数 | 必ず |
| `counts.done` | 整数 | 必ず |
| `counts.pending` | 整数 | 必ず |
| `counts.total` | 整数 | 必ず |
| `fetched_at` | ISO 8601 の時刻 (空あり) | 必ず |
| `partial_reason` | 文字 | 無い時がある |
| `refresh_error` | 文字 (空あり) | 必ず |
| `refreshing` | 真偽 | 必ず |
| `tasks` | 並び | 必ず |
| `tasks[].assignee` | 文字 (空あり) | 必ず |
| `tasks[].child_session_id` | 文字 (空あり) | 必ず |
| `tasks[].ci_status` | `success` `failure` `pending` `unknown` | 必ず |
| `tasks[].created` | 文字 | 必ず |
| `tasks[].delegation_run_id` | 文字 (空あり) | 必ず |
| `tasks[].delegation_status` | 文字 (空あり) | 必ず |
| `tasks[].execution.artifacts` | 並び | 必ず |
| `tasks[].execution.artifacts[].label` | 文字 | 必ず |
| `tasks[].execution.artifacts[].url` | 文字 (空あり) | 必ず |
| `tasks[].execution.current_action` | 組 (空あり) | 必ず |
| `tasks[].execution.current_action.label` | 文字 | 無い時がある |
| `tasks[].execution.last_response` | 組 (空あり) | 必ず |
| `tasks[].execution.last_response.text` | 文字 | 無い時がある |
| `tasks[].execution.received_at` | 時刻 (秒) (空あり) | 必ず |
| `tasks[].execution.state` | `not_started` `queued` `launching` `received` `working` `waiting` `stopped` `finished` | 必ず |
| `tasks[].execution.stop_reason` | 文字 (空あり) | 必ず |
| `tasks[].kind` | 文字 | 必ず |
| `tasks[].parent_session_id` | 文字 (空あり) | 必ず |
| `tasks[].path` | 文字 | 必ず |
| `tasks[].pr.number` | 整数 | 無い時がある |
| `tasks[].pr.state` | 文字 | 無い時がある |
| `tasks[].pr.url` | 文字 (空あり) | 無い時がある |
| `tasks[].project` | 文字 | 必ず |
| `tasks[].repo_path` | 文字 | 必ず |
| `tasks[].source_session` | 文字 (空あり) | 必ず |
| `tasks[].status` | `pending` `delegated` `done` `cancelled` | 必ず |
| `tasks[].subsidiary_id` | 文字 (空あり) | 必ず |
| `tasks[].title` | 文字 | 必ず |

1 件も無い時: 「当たるタスクはありません。」

断り:

- `taskflow_unavailable`: この Cc では、タスクの一覧を使えません。
- `taskflow_actio_unavailable_or_invalid_scope`: Actio からタスクを読めませんでした。つながりと権限を確かめてください。
