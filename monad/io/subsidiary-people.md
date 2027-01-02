# 子会社の依頼と止めた人 (`subsidiary-people`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#subsidiary-people`。Cc の画面でだけ開ける

受け取る値 (`#subsidiary-people?名前=値`): `id`

必須パーツ:

- `subsidiary-title`: どの子会社を見ているかを確かめます。
- `subsidiary-locks`: 受付を止められた人を見て、解きます。
- `subsidiary-requests`: どの依頼を通し、どれを断ったかを確かめます。

## 読む

### `subsidiaries.get`

子会社 1 件と、委託の写し・ロック・最近の依頼・チーム。段は `read`。使うパーツ: `subsidiary-locks`、`subsidiary-requests`、`subsidiary-title`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `locks[].id` | 整数 | 必ず |
| `locks[].locked_at` | 時刻 (ミリ秒) | 必ず |
| `locks[].platform` | `discord` `slack` | 必ず |
| `locks[].platform_user_id` | 文字 | 必ず |
| `locks[].reason` | 文字 | 必ず |
| `locks[].user_label` | 文字 | 必ず |
| `requests[].created_at` | 時刻 (ミリ秒) | 必ず |
| `requests[].decision` | `allow` `deny` | 必ず |
| `requests[].id` | 文字 | 必ず |
| `requests[].instruction` | 文字 | 必ず |
| `requests[].locked` | 整数 | 必ず |
| `requests[].reason` | 文字 | 必ず |
| `requests[].user_label` | 文字 | 必ず |
| `requests[].violations_json` | 文字 | 必ず |
| `subsidiary` | 組 | 必ず |
| `subsidiary.display_name` | 文字 | 必ず |
| `subsidiary.mode` | `subsidiary` `desk` | 必ず |
| `subsidiary.name` | 文字 | 必ず |

1 件も無い時: 「止めた人はいません。」、「当たる依頼はありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。
- `not_found`: 見つかりません。

## 行う

### `subsidiaries.unlock`

受付を止められた人を解く。段は `human`。行う前に確かめる。使うパーツ: `subsidiary-locks`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |
| `platform` | 文字、20 文字まで | 必須 | `{platform}` |
| `platform_user_id` | 文字、64 文字まで | 必須 | `{platform_user_id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。

## 移る先

`#subsidiaries`、`#subsidiary`、`#subsidiary-notices`、`#subsidiary-tasks`、`#subsidiary-teams`、`/subsidiaries`
