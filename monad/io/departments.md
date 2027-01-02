# 部署 (`departments`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

会社の中でセッションを束ね、起動の既定・見せる物・ルールを部署ごとに分けます。

開く所: `/ui#departments`。Cc の画面でだけ開ける

受け取る値 (`#departments?名前=値`): `company`

必須パーツ:

- `company-pick`: 本社か、どの子会社の部署を見るかを決めます。
- `department-list`: 会社の部署と、廃止した部署を見ます。
- `department-create`: 足りない部署を作ります。

## 読む

### `subsidiaries.list`

子会社と本社内の窓口の一覧。トークンは、あるかどうかだけ。段は `read`。使うパーツ: `company-pick`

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

### `departments.list`

会社ごとの部署の一覧。段は `read`。使うパーツ: `department-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `subsidiary_id` | 文字、120 文字まで | 任意 | ` {$props.company}` |
| `include_archived` | `1` | 任意 | `1` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `departments[].archived` | 真偽 | 必ず |
| `departments[].description` | 文字 | 必ず |
| `departments[].id` | 文字 | 必ず |
| `departments[].is_default` | 真偽 | 必ず |
| `departments[].name` | 文字 | 必ず |
| `departments[].settings_error` | 文字 (空あり) | 必ず |
| `departments[].slug` | 文字 | 必ず |
| `departments[].sort_order` | 整数 | 必ず |
| `departments[].use_case_id` | 文字 (空あり) | 必ず |

1 件も無い時: 「この会社の部署はまだありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。

### `use-cases.list`

使い方 (部署のセッションが何をするか) の一覧。段は `read`。使うパーツ: `department-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `use_cases[].id` | 文字 | 必ず |
| `use_cases[].name` | 文字 | 必ず |

1 件も無い時: 「使い方は廃止されています。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

## 行う

### `departments.archive`

部署を廃止する。段は `human`。行う前に確かめる。使うパーツ: `department-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `department_not_found`: 部署が見つかりません。

### `departments.restore`

廃止した部署を戻す。段は `human`。行う前に確かめる。使うパーツ: `department-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `department_not_found`: 部署が見つかりません。

### `departments.create`

部署を作る。会社は後から変えられない。段は `human`。使うパーツ: `department-create`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `name` | 文字、100 文字まで | 必須 | 入力欄「名前」 |
| `slug` | 文字、100 文字まで | 必須 | 入力欄「短い名前」 |
| `subsidiary_id` | 文字、120 文字まで | 任意 | `{$props.company??$props.none.skip}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `department.id` | 文字 | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `invalid_department`: 部署の中身の形が違います。短い名前、起動の既定、担当プロジェクトを確かめてください。
- `subsidiary_not_found`: 子会社が見つかりません。
- `department_slug_taken`: その短い名前は、ほかの部署が使っています。

## 移る先

`#department`、`#departments`、`/departments`
