# dots に任せる任務 (`missions`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

dots の依頼は AI の判断です。ここでの操作だけが、人の判断として残ります。

開く所: `/ui#missions`。Cc の画面でだけ開ける

必須パーツ:

- `mission-requests`: 人の判断を待つ依頼を、承認・受け入れします。
- `mission-list`: どの任務が動いているかを見て、止めます。
- `mission-create`: 新しい任務を dots に任せます。

## 読む

### `missions.requests`

dots が出した依頼と、今できること。段は `read`。使うパーツ: `mission-requests`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `limit` | 整数、1 から 500 | 任意 | `200` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `requests[].actions` | `approve` `reject` `accept` `effect_confirmed` `effect_not_met`の並び | 必ず |
| `requests[].completion_criteria` | 文字 | 必ず |
| `requests[].error` | 文字 (空あり) | 必ず |
| `requests[].id` | 文字 | 必ず |
| `requests[].kind` | 文字 | 必ず |
| `requests[].mission_name` | 文字 | 必ず |
| `requests[].outcome_refs` | 文字の並び | 必ず |
| `requests[].outcome_summary` | 文字 (空あり) | 必ず |
| `requests[].project_code` | 文字 | 必ず |
| `requests[].purpose` | 文字 | 必ず |
| `requests[].request_key` | 文字 | 必ず |
| `requests[].state` | `waiting_human` `rejected` `queued` `launching` `launch_unknown` `launch_failed` `attached` `dispatched` `execution_finished` `outcome_recorded` `accepted` `effect_confirmed` `effect_not_met` | 必ず |
| `requests[].target_key` | 文字 | 必ず |
| `requests[].updated_at` | 時刻 (ミリ秒) | 必ず |

1 件も無い時: 「当たる依頼はありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `management_unavailable`: この Cc では、任務の台帳を読めません。

### `missions.list`

dots に任せた任務の一覧。段は `read`。使うパーツ: `mission-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `missions[].allow_ai_only_evidence` | 真偽 | 必ず |
| `missions[].allowed_kinds` | 文字の並び | 必ず |
| `missions[].autonomous_evaluation` | 真偽 | 必ず |
| `missions[].daily_request_limit` | 整数 | 必ず |
| `missions[].human_gate_kinds` | 文字の並び | 必ず |
| `missions[].id` | 文字 | 必ず |
| `missions[].requires_effect_check` | 真偽 | 必ず |
| `missions[].status` | `active` `stopped` | 必ず |

1 件も無い時: 「任務はまだありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `management_unavailable`: この Cc では、任務の台帳を読めません。

### `projects.list`

プロジェクトのコードの一覧。段は `read`。使うパーツ: `mission-create`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `project_codes` | 並び | 必ず |
| `project_codes[].code` | 文字 | 必ず |
| `project_codes[].project` | 文字 | 必ず |

断り:

- `project_codes_unavailable`: この Cc では、プロジェクトの登録簿を読めません。

## 行う

### `missions.approve`

dots の依頼を承認する。段は `human`。行う前に確かめる。使うパーツ: `mission-requests`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |
| `actor` | 文字、200 文字まで | 必須 | `web:{$state.actor}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `management_disabled`: この Cc では、任務の書き込みを切ってあります。

### `missions.reject`

dots の依頼を却下する。段は `human`。行う前に確かめる。使うパーツ: `mission-requests`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |
| `actor` | 文字、200 文字まで | 必須 | `web:{$state.actor}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `management_disabled`: この Cc では、任務の書き込みを切ってあります。

### `missions.accept`

依頼の成果を受け入れる。段は `human`。行う前に確かめる。使うパーツ: `mission-requests`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |
| `actor` | 文字、200 文字まで | 必須 | `web:{$state.actor}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `management_disabled`: この Cc では、任務の書き込みを切ってあります。

### `missions.effect-confirmed`

効果があったと記録する。段は `human`。行う前に確かめる。使うパーツ: `mission-requests`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |
| `actor` | 文字、200 文字まで | 必須 | `web:{$state.actor}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `management_disabled`: この Cc では、任務の書き込みを切ってあります。

### `missions.effect-not-met`

効果が無かったと記録する。段は `human`。行う前に確かめる。使うパーツ: `mission-requests`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |
| `actor` | 文字、200 文字まで | 必須 | `web:{$state.actor}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `management_disabled`: この Cc では、任務の書き込みを切ってあります。

### `missions.update`

任務で AI に任せる範囲を変える。段は `human`。行う前に確かめる。使うパーツ: `mission-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |
| `allow_ai_only_evidence` | 真偽 | 任意 | `true`、`false` |
| `autonomous_evaluation` | 真偽 | 任意 | `true`、`false` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `management_disabled`: この Cc では、任務の書き込みを切ってあります。

### `missions.stop`

任務を止める。段は `human`。行う前に確かめる。使うパーツ: `mission-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `management_disabled`: この Cc では、任務の書き込みを切ってあります。

### `missions.resume`

止めた任務を再開する。段は `human`。行う前に確かめる。使うパーツ: `mission-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `management_disabled`: この Cc では、任務の書き込みを切ってあります。

### `missions.renew-token`

任務のつなぐ鍵を作り直す。鍵はこの答えにだけ出る。段は `human`。行う前に確かめる。使うパーツ: `mission-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `management_disabled`: この Cc では、任務の書き込みを切ってあります。

つなぐ鍵の平文は、この答えに 1 度だけ出る。前の鍵は使えなくなる。

### `missions.create`

任務を作る。つなぐ鍵はこの答えにだけ出る。段は `human`。行う前に確かめる。使うパーツ: `mission-create`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `name` | 文字、100 文字まで | 必須 | 入力欄「名前」 |
| `project_codes` | 文字の並び | 必須 | 入力欄「プロジェクト」 |
| `goal` | 文字、4000 文字まで | 必須 | 入力欄「目標」 |
| `allowed_kinds` | 文字の並び | 必須 | 入力欄「dots がすぐ頼める種類」 |
| `human_gate_kinds` | 文字の並び | 任意 | 入力欄「人の承認が要る種類」 |
| `requires_effect_check` | 真偽 | 任意 | 入力欄「受け入れた後に、効果を確かめる」 |
| `allow_ai_only_evidence` | 真偽 | 任意 | 入力欄「AI が出した根拠だけの依頼も受ける」 |
| `autonomous_evaluation` | 真偽 | 任意 | 入力欄「受け入れと効果の確かめを dots に任せる」 |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `token` | 文字 | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `management_disabled`: この Cc では、任務の書き込みを切ってあります。

つなぐ鍵の平文は、この答えに 1 度だけ出る。画面は、行った人に見せるだけで、どこにも残さない。

## 移る先

`/management`
