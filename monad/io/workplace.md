# 職場 (`workplace`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

会話のあるセッションの一覧です。会話はセッションの動いている PC にあるので、C++ 版の Cc では一覧も会話も出ません。動いている自分のセッションとは「会話」で話せます。

開く所: `/ui#workplace`。Cc の画面でだけ開ける

必須パーツ:

- `session-talks`: 話の続きをするセッションを選びます。
- `session-start`: 新しい仕事を始めます。

## 読む

### `session-talk.list`

会話のあるセッションの一覧。動いている物と途絶えた物。段は `read`。使うパーツ: `session-talks`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `GET /v1/sessions`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `sessions[].branch` | 文字 (空あり) | 必ず |
| `sessions[].category` | `taskflow` `conversation` | 必ず |
| `sessions[].current_task` | 文字 (空あり) | 必ず |
| `sessions[].id` | 文字 | 必ず |
| `sessions[].unread` | 整数 | 必ず |

1 件も無い時: 「当たる会話はありません。」、「当たるセッションはありません。」

C++ の口は、いつも空の並びを返す。今の画面は、会社と部署の名前、未読の数を別の口 (/v1/departments、/v1/subsidiaries、/v1/sessions/:id/messages/unread) から 1 件ずつ集めて合わせている。宣言ではできないので、この答えに入れる (company は会社の名前で、本社は null、department は部署の名前、unread は見ている人の未読の数)。

### `delegation.templates`

委託のテンプレートの一覧。止めた物も入る。段は `read`。使うパーツ: `session-start`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `GET /v1/delegation/templates/all`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `templates` | 並び | 必ず |
| `templates[].call_name` | 文字 | 必ず |
| `templates[].title` | 文字 | 必ず |

断り:

- `invalid_category`: その役割はありません。

### `subsidiaries.list`

子会社と本社内の窓口の一覧。トークンは、あるかどうかだけ。段は `read`。使うパーツ: `session-start`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `subsidiaries` | 並び | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。

### `departments.list`

会社ごとの部署の一覧。段は `read`。使うパーツ: `session-start`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `subsidiary_id` | 文字、120 文字まで | 任意 | `{$state.company}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `departments` | 並び | 必ず |
| `departments[].id` | 文字 | 必ず |
| `departments[].name` | 文字 | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。

## 行う

### `session-talk.start`

新しいセッションを起こす。段は `human`。行う前に確かめる。使うパーツ: `session-start`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、各自の Nexus の側で始める。作業を頼む時は「依頼窓口」を使う。 想定する口: `POST /v1/admin/spawn-session`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `template` | 文字、200 文字まで | 任意 | 入力欄「委託のひな形」 |
| `inject_prompt` | 真偽 | 任意 | 入力欄「ひな形の文も送る」 |
| `provider` | `claude` `codex` `gemini` `agy` `grok` `gemma4-12` | 任意 | 入力欄「AI」 |
| `department` | 文字、120 文字まで | 任意 | 入力欄「部署」 |
| `project` | 文字、100 文字まで | 任意 | 入力欄「プロジェクト」 |
| `cwd` | 文字、1000 文字まで | 任意 | 入力欄「作業フォルダ」 |
| `branch` | 文字、300 文字まで | 任意 | 入力欄「ブランチ」 |
| `worktree` | 真偽 | 任意 | 入力欄「専用の作業フォルダを作る」 |
| `mode` | `tab` `window` | 任意 | 入力欄「開き方」 |
| `prompt` | 文字、20000 文字まで | 任意 | 入力欄「初めに送る文」 |
| `subsidiary_id` | 文字、120 文字まで | 任意 | `{$state.company}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `invalid_body`: 入れた中身の形が違います。
- `not_found`: 見つかりません。

args はひな形の引数、options は実行時の設定で、どちらも欄の名前がひな形で決まる ({名前: 値})。宣言の画面からは渡さない。

## 移る先

`#chats`、`#session`
