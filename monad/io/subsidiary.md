# 子会社 1 件 (`subsidiary`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc は、子会社の Bot を動かしません。

開く所: `/ui#subsidiary`。Cc の画面でだけ開ける

受け取る値 (`#subsidiary?名前=値`): `id`

必須パーツ:

- `subsidiary-title`: どの子会社を見ているかを確かめます。
- `subsidiary-editor`: 出向く先・受けてよい作業・関係プロジェクトを直します。
- `subsidiary-bot`: 子会社の Bot を起こし、止めます。

## 読む

### `subsidiaries.get`

子会社 1 件と、委託の写し・ロック・最近の依頼・チーム。段は `read`。使うパーツ: `subsidiary-bot`、`subsidiary-editor`、`subsidiary-title`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `subsidiary` | 組 | 必ず |
| `subsidiary.bot_token_set` | 真偽 | 必ず |
| `subsidiary.channel_id` | 文字 (空あり) | 必ず |
| `subsidiary.display_name` | 文字 | 必ず |
| `subsidiary.enabled` | 真偽 | 必ず |
| `subsidiary.guard_model` | 文字 | 必ず |
| `subsidiary.guard_scope` | 文字 | 必ず |
| `subsidiary.guild_id` | 文字 (空あり) | 必ず |
| `subsidiary.id` | 文字 | 必ず |
| `subsidiary.mode` | `subsidiary` `desk` | 必ず |
| `subsidiary.name` | 文字 | 必ず |
| `subsidiary.platform` | `discord` `slack` | 必ず |
| `subsidiary.projects` | 文字の並び | 必ず |
| `subsidiary.running` | 真偽 | 必ず |
| `teams` | 並び | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。
- `not_found`: 見つかりません。

### `projects.list`

プロジェクトのコードの一覧。段は `read`。使うパーツ: `subsidiary-editor`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `project_codes` | 並び | 必ず |
| `project_codes[].project` | 文字 | 必ず |

断り:

- `project_codes_unavailable`: この Cc では、プロジェクトの登録簿を読めません。

## 行う

### `subsidiaries.update`

子会社の設定を変える。段は `human`。使うパーツ: `subsidiary-base`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `display_name` | 文字、120 文字まで | 任意 | 入力欄「見せる名前」 |
| `mode` | `subsidiary` `desk` | 任意 | 入力欄「種類」 |
| `platform` | `discord` `slack` | 任意 | 入力欄「出向く先」 |
| `guild_id` | 文字 (空あり)、64 文字まで | 任意 | 入力欄「サーバの ID」 |
| `channel_id` | 文字 (空あり)、64 文字まで | 任意 | 入力欄「受付のチャンネルの ID」 |
| `guard_model` | 文字、64 文字まで | 任意 | 入力欄「受付を見張る AI」 |
| `guard_scope` | 文字、8000 文字まで | 任意 | 入力欄「受けてよい作業」 |
| `projects` | 文字の並び | 任意 | 入力欄「関係プロジェクト」 |
| `enabled` | 真偽 | 任意 | 入力欄「有効にする」 |
| `id` | 文字、200 文字まで | 必須 | `{$props.subsidiary.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `invalid_body`: 入れた中身の形が違います。
- `not_found`: 見つかりません。
- `default_team_not_owned_by_subsidiary`: 既定のチームには、この子会社のチームだけを選べます。

### `subsidiaries.remove`

子会社を消す。チームを持つ物は消せない。段は `human`。行う前に確かめる。使うパーツ: `subsidiary-remove`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.subsidiary.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `not_found`: 見つかりません。
- `subsidiary_has_teams`: チームを持つ子会社は消せません。やめる時は無効にしてください。

### `subsidiaries.start`

子会社の Bot を起こす。段は `human`。行う前に確かめる。使うパーツ: `subsidiary-bot`

**C++ の Cc に、まだ口が無い。** 子会社の Bot は、依頼からセッションを起こすための物で、C++ 版の Cc は動かさない決まりである。今の口は、いつも断るだけである。 想定する口: `POST /v1/subsidiaries/:id/start`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字 | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

### `subsidiaries.restart`

子会社の Bot を起こし直す。段は `human`。行う前に確かめる。使うパーツ: `subsidiary-bot`

**C++ の Cc に、まだ口が無い。** 子会社の Bot は、依頼からセッションを起こすための物で、C++ 版の Cc は動かさない決まりである。今の口は、いつも断るだけである。 想定する口: `POST /v1/subsidiaries/:id/restart`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字 | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

### `subsidiaries.stop`

子会社の Bot を止める。段は `human`。行う前に確かめる。使うパーツ: `subsidiary-bot`

**C++ の Cc に、まだ口が無い。** 子会社の Bot は、依頼からセッションを起こすための物で、C++ 版の Cc は動かさない決まりである。今の口は、いつも断るだけである。 想定する口: `POST /v1/subsidiaries/:id/stop`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字 | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

## 移る先

`#subsidiaries`、`#subsidiary-notices`、`#subsidiary-people`、`#subsidiary-tasks`、`#subsidiary-teams`、`/subsidiaries`
