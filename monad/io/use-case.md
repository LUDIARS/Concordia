# 使い方 1 件 (`use-case`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#use-case`。Cc の画面でだけ開ける

受け取る値 (`#use-case?名前=値`): `id`

必須パーツ:

- `use-case`: AI がしてよい事と、先に渡す文を直します。
- `use-case-fix-list`: 同じ間違いを繰り返していないかを見ます。
- `use-case-fix-add`: 間違えた答えを、正しい内容で直します。

## 読む

### `use-cases.get`

使い方 1 件。段は `read`。使うパーツ: `use-case`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `use_case.archived` | 真偽 | 必ず |
| `use_case.format_name` | 文字 | 必ず |
| `use_case.id` | 文字 | 必ず |
| `use_case.intake_enabled` | 真偽 | 必ず |
| `use_case.name` | 文字 | 必ず |
| `use_case.pre_data` | 文字 | 必ず |
| `use_case.slug` | 文字 | 必ず |
| `use_case.summary` | 文字 | 必ず |
| `use_case.updated_at` | 時刻 (ミリ秒) | 必ず |
| `use_case.use_requester_profile` | 真偽 | 必ず |
| `use_case.work_mode` | `edit` `read-only` | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。
- `use_case_not_found`: この使い方は見つかりません。

### `use-case-fixes.list`

使い方への、人の訂正 (新しい順)段は `read`。使うパーツ: `use-case-fix-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |
| `include_inactive` | `1` | 任意 | `1` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `corrections[].active` | 整数 | 必ず |
| `corrections[].author` | 文字 | 必ず |
| `corrections[].correction` | 文字 | 必ず |
| `corrections[].created_at` | 時刻 (ミリ秒) | 必ず |
| `corrections[].id` | 文字 | 必ず |
| `corrections[].question` | 文字 | 必ず |
| `corrections[].source` | `discord` `webui` `api` | 必ず |
| `corrections[].subsidiary_id` | 文字 (空あり) | 必ず |

1 件も無い時: 「訂正はまだありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。
- `use_case_not_found`: この使い方は見つかりません。

### `subsidiaries.list`

子会社と本社内の窓口の一覧。トークンは、あるかどうかだけ。段は `read`。使うパーツ: `use-case-fix-add`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `subsidiaries` | 並び | 必ず |
| `subsidiaries[].display_name` | 文字 | 必ず |
| `subsidiaries[].id` | 文字 | 必ず |
| `subsidiaries[].name` | 文字 | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。

## 行う

### `use-cases.edit`

使い方を直す。段は `human`。使うパーツ: `use-case-edit`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `name` | 文字、100 文字まで | 任意 | 入力欄「名前」 |
| `work_mode` | `edit` `read-only` | 任意 | 入力欄「AI がしてよい事」 |
| `summary` | 文字、2000 文字まで | 任意 | 入力欄「何をするか」 |
| `pre_data` | 文字、50000 文字まで | 任意 | 入力欄「先に渡す文」 |
| `use_requester_profile` | 真偽 | 任意 | 入力欄「始める時に、依頼者メモ (技術の経験、していること) を渡す」 |
| `intake_enabled` | 真偽 | 任意 | 入力欄「答える前に、知りたい事、技術の経験、役職、目的を聞く」 |
| `id` | 文字、200 文字まで | 必須 | `{$props.use.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `secret_in_content`: 鍵やトークンのような文字が入っているので、保存しませんでした。消してから、もう一度送ってください。
- `invalid_use_case`: 名前か短い名前の形が違います。短い名前は、英小文字、数字、- で書きます。
- `use_case_slug_taken`: 同じ短い名前の物が、もうあります。
- `use_case_not_found`: この使い方は見つかりません。

### `use-cases.retire`

使い方を廃止にする。段は `human`。行う前に確かめる。使うパーツ: `use-case-edit`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.use.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `use_case_not_found`: この使い方は見つかりません。

### `use-cases.bring-back`

廃止にした使い方を戻す。段は `human`。使うパーツ: `use-case-edit`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.use.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `use_case_not_found`: この使い方は見つかりません。

### `use-cases.remove`

使い方を消す。部署が使っている物は消せない。段は `human`。行う前に確かめる。使うパーツ: `use-case-edit`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.use.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `use_case_not_found`: この使い方は見つかりません。
- `use_case_in_use`: 部署が使っているので、消せません。

### `use-case-fixes.edit`

人の訂正を直す・有効と無効を切り替える。段は `human`。使うパーツ: `use-case-fix-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |
| `fix` | 文字、200 文字まで | 必須 | `{id}` |
| `active` | 真偽 | 任意 | `false`、`true` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `secret_in_content`: 鍵やトークンのような文字が入っているので、保存しませんでした。消してから、もう一度送ってください。
- `invalid_correction`: 訂正の中身の形が違います。
- `correction_not_found`: この訂正は、もうありません。

### `use-case-fixes.remove`

人の訂正を消す。段は `human`。行う前に確かめる。使うパーツ: `use-case-fix-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |
| `fix` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `correction_not_found`: この訂正は、もうありません。

### `use-case-fixes.add`

人の訂正を足す。段は `human`。使うパーツ: `use-case-fix-add`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `subsidiary_id` | 文字 (空あり)、120 文字まで | 任意 | 入力欄「会社」 |
| `question` | 文字、4000 文字まで | 任意 | 入力欄「何についての訂正か」 |
| `correction` | 文字、8000 文字まで | 必須 | 入力欄「正しい内容」 |
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `secret_in_content`: 鍵やトークンのような文字が入っているので、保存しませんでした。消してから、もう一度送ってください。
- `invalid_correction`: 訂正の中身の形が違います。
- `use_case_not_found`: この使い方は見つかりません。

## 移る先

`#use-cases`
