# 報告を集める企画 (`bounty-events`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

期間の中に選んだ受付口から来た報告を、企画に結びます。企画の外の報告も、いつも通り受けます。

開く所: `/ui#bounty-events`。Cc の画面でだけ開ける

必須パーツ:

- `bounty-event-list`: 今の企画を見て、直すか早く終えます。

## 読む

### `bounty.events`

バグ報告の企画の一覧。段は `read`。使うパーツ: `bounty-event-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `events[].channels` | `discord` `session` `cocoiru`の並び | 必ず |
| `events[].ended_early_at` | 時刻 (ミリ秒) (空あり) | 必ず |
| `events[].ends_at` | 時刻 (ミリ秒) | 必ず |
| `events[].guidance` | 文字 | 必ず |
| `events[].id` | 文字 | 必ず |
| `events[].phase` | `scheduled` `open` `ended` | 必ず |
| `events[].projects` | 文字の並び | 必ず |
| `events[].starts_at` | 時刻 (ミリ秒) | 必ず |
| `events[].title` | 文字 | 必ず |

1 件も無い時: 「企画はまだありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `bounty_unavailable`: この Cc では、バグ報告の台帳を読めません。

### `projects.list`

プロジェクトのコードの一覧。段は `read`。使うパーツ: `bounty-event-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `project_codes` | 並び | 必ず |
| `project_codes[].code` | 文字 | 必ず |
| `project_codes[].project` | 文字 | 必ず |

断り:

- `project_codes_unavailable`: この Cc では、プロジェクトの登録簿を読めません。

## 行う

### `bounty.update-event`

企画の題名・案内・対象を変える。段は `human`。使うパーツ: `bounty-event-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `title` | 文字、100 文字まで | 任意 | 入力欄「題名」 |
| `guidance` | 文字、1000 文字まで | 任意 | 入力欄「案内の文 (1 行)」 |
| `projects` | 文字の並び | 任意 | 入力欄「プロジェクト」 |
| `channels` | 文字の並び | 任意 | 入力欄「受付口」 |
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `bounty_disabled`: この Cc では、バグ報告の書き込みを切ってあります。
- `event_not_found`: この企画は見つかりません。
- `event_ended`: 終わった企画は変えられません。
- `event_projects_reduced`: 始まった企画の対象は減らせません。
- `title_invalid`: 題名は 100 文字までの 1 行にしてください。
- `guidance_invalid`: 案内は 1000 文字までの 1 行にしてください。
- `projects_invalid`: 対象のプロジェクトは 1 つから 50 までです。
- `unknown_project`: 登録の無いプロジェクトが入っています。
- `channels_invalid`: 受付の入口を 1 つ以上選んでください。
- `state_changed`: ほかの操作が先に入りました。読み直してから、もう一度行ってください。

### `bounty.end-event`

企画を早く終える。段は `human`。行う前に確かめる。使うパーツ: `bounty-event-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `bounty_disabled`: この Cc では、バグ報告の書き込みを切ってあります。
- `event_not_found`: この企画は見つかりません。
- `event_ended`: 終わった企画は変えられません。
- `state_changed`: ほかの操作が先に入りました。読み直してから、もう一度行ってください。

## 移る先

`#bounty`、`/bounty`
