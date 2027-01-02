# 子会社と窓口 (`subsidiaries`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

別の Discord や Slack へ出向く子会社と、本社の中の軽い窓口です。C++ 版の Cc は、子会社の Bot を動かしません。

開く所: `/ui#subsidiaries`。Cc の画面でだけ開ける

必須パーツ:

- `subsidiary-list`: どの子会社と窓口が動いているか、止めた人がいるかを見ます。
- `subsidiary-create`: 新しい子会社か、本社内の窓口を足します。

## 読む

### `subsidiaries.list`

子会社と本社内の窓口の一覧。トークンは、あるかどうかだけ。段は `read`。使うパーツ: `subsidiary-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `subsidiaries[].channel_id` | 文字 (空あり) | 必ず |
| `subsidiaries[].delegations` | 並び | 必ず |
| `subsidiaries[].display_name` | 文字 | 必ず |
| `subsidiaries[].enabled` | 真偽 | 必ず |
| `subsidiaries[].guild_id` | 文字 (空あり) | 必ず |
| `subsidiaries[].id` | 文字 | 必ず |
| `subsidiaries[].lock_count` | 整数 | 必ず |
| `subsidiaries[].mode` | `subsidiary` `desk` | 必ず |
| `subsidiaries[].name` | 文字 | 必ず |
| `subsidiaries[].platform` | `discord` `slack` | 必ず |
| `subsidiaries[].requests_24h.allow` | 整数 | 必ず |
| `subsidiaries[].requests_24h.deny` | 整数 | 必ず |
| `subsidiaries[].running` | 真偽 | 必ず |

1 件も無い時: 「当たる子会社はありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。

### `projects.list`

プロジェクトのコードの一覧。段は `read`。使うパーツ: `subsidiary-create`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `project_codes` | 並び | 必ず |
| `project_codes[].project` | 文字 | 必ず |

断り:

- `project_codes_unavailable`: この Cc では、プロジェクトの登録簿を読めません。

## 行う

### `subsidiaries.create`

子会社か、本社内の窓口を足す。段は `human`。使うパーツ: `subsidiary-create`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `name` | 文字、120 文字まで | 必須 | 入力欄「名前」 |
| `display_name` | 文字、120 文字まで | 任意 | 入力欄「見せる名前」 |
| `mode` | `subsidiary` `desk` | 任意 | 入力欄「種類」 |
| `platform` | `discord` `slack` | 任意 | 入力欄「出向く先」 |
| `guild_id` | 文字 (空あり)、64 文字まで | 任意 | 入力欄「サーバの ID」 |
| `channel_id` | 文字 (空あり)、64 文字まで | 任意 | 入力欄「受付のチャンネルの ID」 |
| `guard_model` | 文字、64 文字まで | 任意 | 入力欄「受付を見張る AI」 |
| `guard_scope` | 文字、8000 文字まで | 任意 | 入力欄「受けてよい作業」 |
| `projects` | 文字の並び | 任意 | 入力欄「関係プロジェクト」 |
| `enabled` | 真偽 | 任意 | 入力欄「有効にする」 |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `subsidiary.id` | 文字 | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `invalid_body`: 入れた中身の形が違います。
- `name_taken`: その名前は、もう使われています。

## 移る先

`#guard-log`、`#subsidiary`、`/subsidiaries`
