# 子会社のチーム (`subsidiary-teams`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#subsidiary-teams`。Cc の画面でだけ開ける

受け取る値 (`#subsidiary-teams?名前=値`): `id`

必須パーツ:

- `subsidiary-title`: どの子会社を見ているかを確かめます。
- `subsidiary-team-list`: 子会社のチームと、既定のチームを見ます。
- `team-create`: 子会社のチームを作ります。

## 読む

### `subsidiaries.get`

子会社 1 件と、委託の写し・ロック・最近の依頼・チーム。段は `read`。使うパーツ: `subsidiary-team-list`、`subsidiary-title`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `subsidiary` | 組 | 必ず |
| `subsidiary.default_team_id` | 文字 (空あり) | 必ず |
| `subsidiary.display_name` | 文字 | 必ず |
| `subsidiary.mode` | `subsidiary` `desk` | 必ず |
| `subsidiary.name` | 文字 | 必ず |
| `teams[].id` | 文字 | 必ず |
| `teams[].name` | 文字 | 必ず |
| `teams[].slug` | 文字 | 必ず |
| `teams[].suspended` | 真偽 | 必ず |

1 件も無い時: 「子会社のチームはまだありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。
- `not_found`: 見つかりません。

## 行う

### `subsidiaries.update`

子会社の設定を変える。段は `human`。行う前に確かめる。使うパーツ: `subsidiary-team-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |
| `default_team_id` | 文字 (空あり)、120 文字まで | 任意 | `{id}`、`null` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `invalid_body`: 入れた中身の形が違います。
- `not_found`: 見つかりません。
- `default_team_not_owned_by_subsidiary`: 既定のチームには、この子会社のチームだけを選べます。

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

`#subsidiaries`、`#subsidiary`、`#subsidiary-notices`、`#subsidiary-people`、`#subsidiary-tasks`、`#team-settings`、`/subsidiaries`
