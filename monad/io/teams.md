# チーム (`teams`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

本社のチームです。子会社のチームは、子会社の画面にあります。C++ 版の Cc では、動いているセッションと使用量の数は出ません。

開く所: `/ui#teams`

必須パーツ:

- `team-list`: どのチームが、いくつのリポジトリを持つかを見ます。
- `team-create`: 足りないチームを作ります。
- `team-numbers`: チームごとの忙しさを見比べます。

## 読む

### `teams.list`

チームの一覧。段は `read`。使うパーツ: `team-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `subsidiary_id` | 文字、100 文字まで | 任意 | `{$props.company}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `teams[].id` | 文字 | 必ず |
| `teams[].name` | 文字 | 必ず |
| `teams[].repos` | 文字の並び | 必ず |
| `teams[].settings_error` | 文字 | 無い時がある |
| `teams[].slug` | 文字 | 必ず |
| `teams[].suspended` | 真偽 | 必ず |

1 件も無い時: 「チームはまだありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。

### `teams.numbers`

チームごとの、目標・進行中の目標・動いているセッション・今日の使用量の数。段は `read`。使うパーツ: `team-numbers`

**C++ の Cc に、まだ口が無い。** 動いているセッションと使用量は、Cc が起こしたセッションの記録から数えていた。C++ 版の Cc はセッションを起こさないので、数える元が無い。 想定する口: `GET /v1/teams/numbers`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `teams[].active_case_count` | 整数 | 必ず |
| `teams[].active_session_count` | 整数 | 必ず |
| `teams[].goal_count` | 整数 | 必ず |
| `teams[].id` | 文字 | 必ず |
| `teams[].name` | 文字 | 必ず |
| `teams[].today_cost_tokens` | 整数 | 必ず |

1 件も無い時: 「チームはまだありません。」

## 行う

### `teams.create`

チームを作る。段は `human`。行う前に確かめる。使うパーツ: `team-create`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `name` | 文字、100 文字まで | 必須 | 入力欄「名前」 |
| `slug` | 文字、100 文字まで | 必須 | 入力欄「短い名前」 |
| `subsidiary_id` | 文字、120 文字まで | 任意 | `{$props.company??$props.none.skip}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `team.id` | 文字 | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `invalid_team`: チームの中身の形が違います。短い名前は小文字の英数字と - だけです。
- `team_slug_taken`: その短い名前は、ほかのチームが使っています。
- `subsidiary_not_found`: 子会社が見つかりません。

## 移る先

`#team`、`#team-settings`、`/teams`
