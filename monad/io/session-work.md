# セッションのタスクと審査 (`session-work`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

セッションの段取りと決まりの効き方は、セッションの動いている PC にあるので、C++ 版の Cc では出ません。タスク、動作確認、審査は出ます。

開く所: `/ui#session-work`

受け取る値 (`#session-work?名前=値`): `id`

必須パーツ:

- `session-phase`: 始めてよいかの確認を待っていないかを見ます。
- `session-tasks`: 残りの仕事を見ます。
- `session-tests`: 動かしているサービスがぶつからないかを見ます。
- `session-prs`: 審査まで進んだかを見ます。
- `session-guard`: 決まりが実際に効いているかを見ます。

## 読む

### `session-talk.get`

セッション 1 件の様子と、進み具合、答えを待つ質問、出来事。段は `read`。使うパーツ: `session-phase`、`session-prs`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `GET /v1/sessions/:id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `session.branch` | 文字 (空あり) | 必ず |
| `session.work_phase.approval_reference` | 文字 (空あり) | 必ず |
| `session.work_phase.design_summary` | 文字 | 必ず |
| `session.work_phase.phase` | `design` `confirmation` `implementation` `adjustment` `unknown` | 必ず |
| `session.work_phase.reason` | 文字 | 必ず |

断り:

- `not_found`: 見つかりません。

今の口は session と events (新しい 200 件) だけを返し、進み具合 (progress_status)、答えの無い質問 (pending_question)、タスクの直近の失敗 (metadata.taskflow_last_failure) は画面が events と metadata から取り出している。宣言ではできないので、progress・questions・failure にして返す。stoppable は、止める相手のプロセスが分かっているか。

### `session-talk.tasks`

セッションが持つ作業の段取り。段は `read`。使うパーツ: `session-tasks`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `GET /v1/sessions/:id/tasks`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `items[].id` | 整数 | 必ず |
| `items[].status` | `pending` `in_progress` `completed` | 必ず |
| `items[].task_text` | 文字 | 必ず |

1 件も無い時: 「このセッションの段取りはありません。」

断り:

- `not_found`: 見つかりません。

### `taskflow.overview`

タスクの一覧 (Actio の写し)段は `read`。使うパーツ: `session-tasks`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `partial_reason` | 文字 | 無い時がある |
| `refresh_error` | 文字 (空あり) | 必ず |
| `refreshing` | 真偽 | 必ず |
| `stale` | 真偽 | 必ず |
| `tasks[].child_session_id` | 文字 (空あり) | 必ず |
| `tasks[].ci_status` | `success` `failure` `pending` `unknown` | 必ず |
| `tasks[].parent_session_id` | 文字 (空あり) | 必ず |
| `tasks[].path` | 文字 | 必ず |
| `tasks[].pr` | 組 (空あり) | 必ず |
| `tasks[].pr.number` | 整数 | 無い時がある |
| `tasks[].pr.state` | 文字 | 無い時がある |
| `tasks[].source_session` | 文字 (空あり) | 必ず |
| `tasks[].status` | `pending` `delegated` `done` `cancelled` | 必ず |
| `tasks[].title` | 文字 | 必ず |

1 件も無い時: 「関わるタスクはありません。」

断り:

- `taskflow_unavailable`: この Cc では、タスクの一覧を使えません。
- `taskflow_actio_unavailable_or_invalid_scope`: Actio からタスクを読めませんでした。つながりと権限を確かめてください。

### `testing.list`

動作確認の宣言。段は `read`。使うパーツ: `session-tests`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `claims[].id` | 整数 | 必ず |
| `claims[].note` | 文字 | 必ず |
| `claims[].service` | 文字 | 必ず |
| `claims[].session_id` | 文字 | 必ず |

1 件も無い時: 「動作確認の宣言はありません。」

### `prs.local`

Revisor の審査の様子。段は `read`。使うパーツ: `session-prs`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `configured` | 真偽 | 必ず |
| `pull_requests[].checkStatus` | 文字 | 必ず |
| `pull_requests[].headRef` | 文字 | 必ず |
| `pull_requests[].id` | 文字 | 必ず |
| `pull_requests[].number` | 数 | 必ず |
| `pull_requests[].repository` | 文字 | 必ず |
| `pull_requests[].status` | 文字 | 必ず |
| `pull_requests[].title` | 文字 | 必ず |

1 件も無い時: 「このブランチの審査はありません。」

Revisor を読めない時も 200 で、base_url が空になる。元の口が返す文 (error) は、画面の口が行えた答えから外すので届かない。

### `session-guard.get`

セッションに、決まりがどう効いているか。段は `read`。使うパーツ: `session-guard`

**C++ の Cc に、まだ口が無い。** フックの判断は各自の Nexus が行い、Cc は届いた記録だけを見せる決まりなので、ここには無い。 想定する口: `GET /v1/harness/reliability/:id/status`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `configured.classifier` | 真偽 | 必ず |
| `configured.ddd` | 真偽 (空あり) | 必ず |
| `configured.ontime_tests_required` | 真偽 (空あり) | 必ず |
| `configured.tests_required` | 真偽 (空あり) | 必ず |
| `configured.work_contract` | 真偽 (空あり) | 必ず |
| `coverage` | 文字 | 必ず |
| `mcp[].at` | 時刻 (ミリ秒) | 必ず |
| `mcp[].name` | 文字 | 必ず |
| `mcp[].status` | 文字 | 必ず |
| `observations[].at` | 時刻 (ミリ秒) | 必ず |
| `observations[].name` | 文字 | 必ず |
| `observations[].reason` | 文字 | 必ず |
| `observations[].status` | 文字 | 必ず |
| `ontime.contracts[].contract` | 文字 | 必ず |
| `ontime.contracts[].key` | 文字 | 必ず |
| `ontime.contracts[].observed` | 整数 | 必ず |
| `ontime.contracts[].predicate_errors` | 整数 | 必ず |
| `ontime.contracts[].violations` | 整数 | 必ず |
| `ontime.since` | 時刻 (ミリ秒) | 必ず |
| `report.text` | 文字 | 無い時がある |
| `samples` | 並び | 必ず |
| `samples[].advice` | 文字 (空あり) | 必ず |
| `samples[].id` | 文字 | 必ず |
| `samples[].model` | 文字 (空あり) | 必ず |
| `samples[].stage` | 文字 | 必ず |
| `samples[].status` | 文字 | 必ず |

1 件も無い時: 「フックからの記録はありません。正常という意味ではありません。」、「まだ見ていません。」、「記録はありません。」、「まだ見本がありません。」

断り:

- `not_found`: 見つかりません。

今の口は observations と mcp を、名前を鍵にした組で返す。宣言は組の鍵を見せられないので、並びにする。

### `session-guard.acceptance`

コードの受け入れ条件と、その証跡。段は `read`。使うパーツ: `session-acceptance`

**C++ の Cc に、まだ口が無い。** フックの判断は各自の Nexus が行い、Cc は届いた記録だけを見せる決まりなので、ここには無い。 想定する口: `GET /v1/harness/reliability/:id/acceptance`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。

### `session-guard.checkpoint`

保存した引き継ぎ。段は `read`。使うパーツ: `session-acceptance`

**C++ の Cc に、まだ口が無い。** フックの判断は各自の Nexus が行い、Cc は届いた記録だけを見せる決まりなので、ここには無い。 想定する口: `GET /v1/harness/reliability/:id/checkpoint`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `checkpoint` | 形の決まらない値 | 必ず |

断り:

- `not_found`: 見つかりません。

## 行う

### `session-guard.advise`

このセッションの頼み方への助言を作り、お知らせとして出す。段は `human`。行う前に確かめる。使うパーツ: `session-guard-view`

**C++ の Cc に、まだ口が無い。** フックの判断は各自の Nexus が行い、Cc は届いた記録だけを見せる決まりなので、ここには無い。 想定する口: `POST /v1/harness/reliability/:id/approach`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。
- `scoped_system_delivery_unavailable`: チームのセッションには、お知らせを出せません。
- `report_unavailable_or_budget_exhausted`: 助言を作れませんでした。まだ材料が足りないか、今日作れる数を超えています。

## 移る先

`#session`
