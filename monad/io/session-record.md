# セッションの作業の記録 (`session-record`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

記録はセッションの動いている PC にあるので、C++ 版の Cc では出ません。

開く所: `/ui#session-record`

受け取る値 (`#session-record?名前=値`): `id`

必須パーツ:

- `session-progress`: どこまで進んだかと、止まった訳を見ます。
- `session-transcript`: 何をしたかを、後からたどります。

## 読む

### `session-talk.get`

セッション 1 件の様子と、進み具合、答えを待つ質問、出来事。段は `read`。使うパーツ: `session-events`、`session-head`、`session-progress`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `GET /v1/sessions/:id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `events[].id` | 整数 | 必ず |
| `events[].kind` | 文字 | 必ず |
| `events[].payload` | 形の決まらない値 | 必ず |
| `events[].ts` | 時刻 (秒) | 必ず |
| `failure` | 組 (空あり) | 必ず |
| `failure.observed_at` | 時刻 (秒) | 無い時がある |
| `failure.operation` | `interactive-completion` `revisor-notice` `session-assignment` `other` | 無い時がある |
| `failure.reason` | 文字 | 無い時がある |
| `progress` | 組 (空あり) | 必ず |
| `progress.design_summary` | 文字 | 無い時がある |
| `progress.label` | 文字 | 無い時がある |
| `progress.plan_status` | 文字 (空あり) | 無い時がある |
| `progress.recap` | 文字 (空あり) | 無い時がある |
| `progress.steps[].content` | 文字 | 無い時がある |
| `progress.steps[].status` | `pending` `in_progress` `completed` | 無い時がある |
| `questions` | 並び | 必ず |
| `questions[].multi_select` | 真偽 | 必ず |
| `questions[].options[].description` | 文字 | 無い時がある |
| `questions[].options[].index` | 整数 | 必ず |
| `questions[].options[].label` | 文字 | 必ず |
| `questions[].question` | 文字 | 必ず |
| `questions[].question_id` | 整数 | 必ず |
| `questions[].ts` | 時刻 (秒) | 必ず |
| `session.branch` | 文字 (空あり) | 必ず |
| `session.current_task` | 文字 (空あり) | 必ず |
| `session.department` | 文字 (空あり) | 必ず |
| `session.id` | 文字 | 必ず |
| `session.last_seen_at` | 時刻 (秒) | 必ず |
| `session.provider` | 文字 | 必ず |
| `session.repo_path` | 文字 | 必ず |
| `session.started_at` | 時刻 (秒) | 必ず |
| `session.status` | `active` `ended` `lost` `abandoned` | 必ず |
| `session.work_phase.phase` | `design` `confirmation` `implementation` `adjustment` `unknown` | 必ず |

1 件も無い時: 「段取りはまだありません。」、「選ぶ物はありません。文で答えます。」、「出来事はありません。」

断り:

- `not_found`: 見つかりません。

今の口は session と events (新しい 200 件) だけを返し、進み具合 (progress_status)、答えの無い質問 (pending_question)、タスクの直近の失敗 (metadata.taskflow_last_failure) は画面が events と metadata から取り出している。宣言ではできないので、progress・questions・failure にして返す。stoppable は、止める相手のプロセスが分かっているか。

### `session-talk.state`

AI が書いた、今の作業の様子。段は `read`。使うパーツ: `session-state`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `GET /v1/stat/:id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `latest` | 組 (空あり) | 必ず |
| `latest.payload.active_repos` | 形の決まらない値 | 無い時がある |
| `latest.payload.context_tokens` | 形の決まらない値 | 無い時がある |
| `latest.payload.cost_tokens` | 形の決まらない値 | 無い時がある |
| `latest.payload.cost_usd` | 形の決まらない値 | 無い時がある |
| `latest.payload.note` | 形の決まらない値 | 無い時がある |
| `latest.payload.open_prs` | 形の決まらない値 | 無い時がある |
| `latest.payload.recent_work` | 形の決まらない値 | 無い時がある |
| `latest.payload.todos_summary` | 形の決まらない値 | 無い時がある |
| `latest.payload.unmerged_branches` | 形の決まらない値 | 無い時がある |
| `latest.ts` | 時刻 (秒) | 無い時がある |

断り:

- `session not found`: このセッションは見つかりません。

### `session-talk.transcript`

セッションの作業の記録 (新しい所から)段は `read`。使うパーツ: `session-transcript`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `GET /v1/sessions/:id/transcript`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |
| `limit` | 文字、4 文字まで | 任意 | `1000` |
| `tail` | `1` | 任意 | `1` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `entries[].id` | 整数 | 必ず |
| `entries[].kind` | 文字 | 必ず |
| `entries[].payload.claude_uuid` | 文字 | 無い時がある |
| `entries[].payload.name` | 文字 | 無い時がある |
| `entries[].payload.phase` | 文字 | 無い時がある |
| `entries[].payload.preview` | 文字 | 無い時がある |
| `entries[].payload.role` | 文字 | 無い時がある |
| `entries[].payload.summary` | 文字 | 無い時がある |
| `entries[].payload.text` | 文字 | 無い時がある |
| `entries[].payload.type` | 文字 | 無い時がある |
| `entries[].seq` | 整数 | 必ず |
| `entries[].ts` | 時刻 (秒) | 必ず |
| `total` | 整数 | 必ず |

1 件も無い時: 「まだ記録がありません。」、「ありません。」

断り:

- `not_found`: 見つかりません。

payload の中身は kind で違う。宣言が見るのは、ここに書いた項目だけ。画像 (media_type と data) は今の画面だけで見せる。

## 行う

### `session-talk.answer`

セッションの質問に答える。段は `human`。行う前に確かめる。使うパーツ: `session-question`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `POST /v1/sessions/:id/answer-question`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.session}` |
| `question_id` | 整数 | 必須 | `{$props.question}` |
| `answer_index` | 整数 | 任意 | `{index}` |
| `other_text` | 文字、2000 文字まで | 任意 | 入力欄「ほかの答えを文で書く」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。
- `question_closed`: この質問は、もう閉じています。
- `already_answered`: もう答えが済んでいます。
- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

### `session-talk.settle`

質問を、ほかの所で答え終わった事にする。段は `human`。行う前に確かめる。使うパーツ: `session-question`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `POST /v1/sessions/:id/pending-question/:question_id/resolve`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.session}` |
| `question_id` | 整数 | 必須 | `{$props.question}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。

### `session-talk.fork`

会話の途中から、新しいセッションを分ける。段は `human`。行う前に確かめる。使うパーツ: `session-transcript`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `POST /v1/sessions/:id/fork`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |
| `claude_uuid` | 文字、128 文字まで | 必須 | `{payload.claude_uuid}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。
- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

## 移る先

`#session`、`/sessions/{$props.session}`
