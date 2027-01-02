# セッション 1 件 (`session`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

会話はセッションの動いている PC にあるので、C++ 版の Cc では開けません。動いている自分のセッションとは「会話」で話せます。

開く所: `/ui#session`

受け取る値 (`#session?名前=値`): `id`

必須パーツ:

- `session-head`: どの仕事か、いまどの段かを見ます。
- `session-messages`: やりとりを読み、質問と許可の確認に答えます。
- `session-input`: 次に頼む事を送ります。
- `session-actions`: 題を直し、違う方へ進んでいる時に止めます。

## 読む

### `session-talk.get`

セッション 1 件の様子と、進み具合、答えを待つ質問、出来事。段は `read`。使うパーツ: `session-actions`、`session-head`、`session-input`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `GET /v1/sessions/:id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `session.branch` | 文字 (空あり) | 必ず |
| `session.current_task` | 文字 (空あり) | 必ず |
| `session.department` | 文字 (空あり) | 必ず |
| `session.id` | 文字 | 必ず |
| `session.last_seen_at` | 時刻 (秒) | 必ず |
| `session.provider` | 文字 | 必ず |
| `session.repo_path` | 文字 | 必ず |
| `session.started_at` | 時刻 (秒) | 必ず |
| `session.status` | `active` `ended` `lost` `abandoned` | 必ず |
| `session.stoppable` | 真偽 | 必ず |
| `session.work_phase.phase` | `design` `confirmation` `implementation` `adjustment` `unknown` | 必ず |

断り:

- `not_found`: 見つかりません。

今の口は session と events (新しい 200 件) だけを返し、進み具合 (progress_status)、答えの無い質問 (pending_question)、タスクの直近の失敗 (metadata.taskflow_last_failure) は画面が events と metadata から取り出している。宣言ではできないので、progress・questions・failure にして返す。stoppable は、止める相手のプロセスが分かっているか。

### `session-talk.messages`

セッションの会話。段は `read`。使うパーツ: `session-messages`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `GET /v1/sessions/:id/messages`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `messages[].author_label` | 文字 | 必ず |
| `messages[].author_type` | `user` `assistant` `thinking` `tool` `task` `system` `delegation` `question` `permission` `summary` | 必ず |
| `messages[].components` | 並び (空あり) | 必ず |
| `messages[].components[].kind` | 文字 | 必ず |
| `messages[].components[].multi_select` | 真偽 | 無い時がある |
| `messages[].components[].options[].description` | 文字 | 無い時がある |
| `messages[].components[].options[].index` | 整数 | 無い時がある |
| `messages[].components[].options[].label` | 文字 | 無い時がある |
| `messages[].content` | 文字 | 必ず |
| `messages[].id` | 整数 | 必ず |
| `messages[].metadata.answer_text` | 文字 | 無い時がある |
| `messages[].metadata.answered` | 真偽 | 無い時がある |
| `messages[].metadata.child_session_id` | 文字 | 無い時がある |
| `messages[].metadata.failure` | 組 | 無い時がある |
| `messages[].metadata.failure.command` | 文字 | 無い時がある |
| `messages[].metadata.failure.error` | 文字 | 無い時がある |
| `messages[].metadata.failure.tool` | 文字 | 無い時がある |
| `messages[].metadata.inject_is_cc` | 真偽 | 無い時がある |
| `messages[].metadata.is_error` | 真偽 | 無い時がある |
| `messages[].metadata.parent_session_id` | 文字 | 無い時がある |
| `messages[].metadata.phase` | 文字 | 無い時がある |
| `messages[].metadata.question_id` | 整数 | 無い時がある |
| `messages[].metadata.request_id` | 文字 | 無い時がある |
| `messages[].metadata.resolved` | 真偽 | 無い時がある |
| `messages[].ts` | 時刻 (秒) | 必ず |

1 件も無い時: 「まだ会話がありません。」、「選ぶ物はありません。文で答えます。」

断り:

- `not_found`: 見つかりません。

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

### `session-talk.permit`

道具を使ってよいかの確認に答える。段は `human`。行う前に確かめる。使うパーツ: `session-message`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `POST /v1/sessions/:id/permission-response`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.session}` |
| `request_id` | 文字、128 文字まで | 必須 | `{$props.message.metadata.request_id}` |
| `decision` | `allow` `deny` | 必須 | `allow`、`deny` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。
- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

### `session-talk.read`

会話を、いちばん新しい所まで読んだ事にする。段は `write`。使うパーツ: `session-messages`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `POST /v1/sessions/:id/messages/read`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。

今の口は、ブラウザの印 (client_id) と最後の文の番号を受ける。宣言は並びの最後を指せないので、番号は省けるようにし、見ている人ごとに覚える。

### `session-talk.send`

セッションへ文を送る。段は `human`。使うパーツ: `session-input`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `POST /v1/sessions/:id/inject`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `text` | 文字、4000 文字まで | 必須 | 入力欄「送る文」 |
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。
- `session_not_connected`: このセッションとは、つながっていません。
- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

### `session-talk.enter`

セッションへ Enter だけを送る。段は `human`。使うパーツ: `session-input`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `POST /v1/sessions/:id/inject`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。
- `session_not_connected`: このセッションとは、つながっていません。
- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

### `session-talk.rename`

セッションの題を変える。段は `human`。使うパーツ: `session-actions`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `POST /v1/sessions/:id/title`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `text` | 文字、200 文字まで | 必須 | 入力欄「新しい題」 |
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。

### `session-talk.ask-title`

AI に、今の作業を短い題にしてもらう。段は `human`。使うパーツ: `session-actions`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `POST /v1/sessions/:id/request-title`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `enqueued` | 真偽 | 必ず |

断り:

- `not_found`: 見つかりません。

### `session-talk.ask-state`

AI に、今の作業の様子を書いてもらう。段は `human`。使うパーツ: `session-actions`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `POST /v1/sessions/:id/request-stat`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `enqueued` | 真偽 | 必ず |

断り:

- `not_found`: 見つかりません。

### `sessions.stop`

走行 1 つを、すぐに止める。段は `human`。行う前に確かめる。使うパーツ: `session-actions`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、止めもしない決まりなので、各自の Nexus の側にある。 想定する口: `POST /v1/admin/stop-session/:id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。

## 移る先

`#session`、`#session-files`、`#session-record`、`#session-work`、`#workplace`、`/sessions/{$props.session}`
