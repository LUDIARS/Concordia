# オーバービュー (`overview`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc では、AI の残量は出ません。各自の Nexus の画面で見ます。

開く所: `/ui#overview`。Cc の画面でだけ開ける

必須パーツ:

- `project-progress`: どのプロジェクトが動き、どこで人を待っているかを見ます。
- `sprint-list`: スプリントの段を見ます。
- `open-task-titles`: 終わっていないタスクを見ます。

## 読む

### `sessions.progress`

動いている走行ごとの、様子と作業。段は `read`。使うパーツ: `project-progress`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `items[].current_task` | 文字 (空あり) | 必ず |
| `items[].group` | 形の決まらない値 | 無い時がある |
| `items[].progress.steps_completed` | 整数 | 必ず |
| `items[].progress.steps_total` | 整数 | 必ず |
| `items[].project` | 文字 | 必ず |
| `items[].session_id` | 文字 | 必ず |
| `items[].size` | 形の決まらない値 | 無い時がある |
| `items[].status` | `working` `human_wait` `stalled` (空あり) | 必ず |
| `items[].status_reason` | 文字 (空あり) | 必ず |

1 件も無い時: 「動いている走行はありません。」

断り:

- `control_disabled`: この Cc では、走行の様子を受けていません。
- `nexus_unavailable`: この Cc は、拠点の Nexus からの報告を受けていません。

### `sprints.list`

スプリントの今の様子 (正本は Actio)段は `read`。使うパーツ: `sprint-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `sprints[].closed` | 真偽 | 必ず |
| `sprints[].dialogue_key` | 文字 | 必ず |
| `sprints[].held` | 真偽 | 必ず |
| `sprints[].phase` | `planning` `implementation` `acceptance` `retrospective` `next_planning` | 必ず |
| `sprints[].sprint_name` | 文字 | 必ず |
| `sprints[].summary` | 文字 | 必ず |
| `sprints[].task_count` | 整数 | 必ず |

1 件も無い時: 「進んでいるスプリントはありません。」

断り:

- `sprint_dialogues_unavailable`: この Cc では、スプリントの様子を受けていません。

### `taskflow.overview`

タスクの一覧 (Actio の写し)段は `read`。使うパーツ: `open-task-titles`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `fetched_at` | ISO 8601 の時刻 (空あり) | 必ず |
| `partial_reason` | 文字 | 無い時がある |
| `refresh_error` | 文字 (空あり) | 必ず |
| `tasks[].path` | 文字 | 必ず |
| `tasks[].status` | `pending` `delegated` `done` `cancelled` | 必ず |
| `tasks[].title` | 文字 | 必ず |

1 件も無い時: 「進んでいるタスクはありません。」

断り:

- `taskflow_unavailable`: この Cc では、タスクの一覧を使えません。
- `taskflow_actio_unavailable_or_invalid_scope`: Actio からタスクを読めませんでした。つながりと権限を確かめてください。

### `usage.quotas`

AI ごとの、1 週間の残り。段は `read`。使うパーツ: `ai-quota`

**C++ の Cc に、まだ口が無い。** 残りを測るのは、契約を持つ各自の Nexus の側である。C++ 版の口は、いつも「未計測」だけを返す。 想定する口: `GET /v1/cost/limits/latest`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `providers[].key` | `chatgpt` `claude` `gemini` `grok` | 必ず |
| `providers[].label` | 文字 | 必ず |
| `providers[].plan` | 文字 (空あり) | 必ず |
| `providers[].remainWeeklyPct` | 整数 (空あり) | 必ず |
| `providers[].resetWeeklyAt` | 時刻 (秒) (空あり) | 必ず |

1 件も無い時: 「計っている AI はありません。」

## 移る先

`#card-handling`、`#device-keys`、`#project-work`、`#proposals`、`/control`
