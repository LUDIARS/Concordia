# 子会社の委託 (`subsidiary-tasks`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc は、委託の写しを見るだけです。写しを変える事と、セッションを起こす事はできません。

開く所: `/ui#subsidiary-tasks`。Cc の画面でだけ開ける

受け取る値 (`#subsidiary-tasks?名前=値`): `id`

必須パーツ:

- `subsidiary-title`: どの子会社を見ているかを確かめます。
- `subsidiary-task-list`: 子会社が持つ委託の写しを見て、既定を決めます。
- `subsidiary-task-add`: 委託を写すか、自分で書いて足します。
- `subsidiary-launch`: 子会社のセッションを起こします。

## 読む

### `subsidiaries.get`

子会社 1 件と、委託の写し・ロック・最近の依頼・チーム。段は `read`。使うパーツ: `subsidiary-launch`、`subsidiary-task-list`、`subsidiary-title`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `delegations` | 並び | 必ず |
| `delegations[]` | 組 | 必ず |
| `delegations[].call_name` | 文字 | 必ず |
| `delegations[].default_cwd` | 文字 (空あり) | 必ず |
| `delegations[].description` | 文字 | 必ず |
| `delegations[].emoji` | 文字 | 必ず |
| `delegations[].is_default` | 真偽 | 必ず |
| `delegations[].model` | 文字 (空あり) | 必ず |
| `delegations[].project` | 文字 (空あり) | 必ず |
| `delegations[].prompt_template` | 文字 | 必ず |
| `delegations[].target_provider` | 文字 | 必ず |
| `delegations[].title` | 文字 | 必ず |
| `subsidiary` | 組 | 必ず |
| `subsidiary.display_name` | 文字 | 必ず |
| `subsidiary.mode` | `subsidiary` `desk` | 必ず |
| `subsidiary.name` | 文字 | 必ず |

1 件も無い時: 「委託の写しはありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。
- `not_found`: 見つかりません。

### `subsidiaries.task-templates`

写しの元にできる委託のテンプレート。段は `read`。使うパーツ: `subsidiary-task-add`

**C++ の Cc に、まだ口が無い。** 委託のテンプレートは各自の Nexus の側に移す決まりで、C++ 版の Cc は、子会社が持つ写しを読むだけである。 想定する口: `GET /v1/delegation/templates`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `templates` | 並び | 必ず |
| `templates[].call_name` | 文字 | 必ず |
| `templates[].title` | 文字 | 必ず |

### `projects.list`

プロジェクトのコードの一覧。段は `read`。使うパーツ: `subsidiary-launch`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `project_codes` | 並び | 必ず |
| `project_codes[].project` | 文字 | 必ず |

断り:

- `project_codes_unavailable`: この Cc では、プロジェクトの登録簿を読めません。

## 行う

### `subsidiaries.put-task`

子会社の委託を足す・書き直す。段は `human`。使うパーツ: `subsidiary-task-add`、`subsidiary-task-list`

**C++ の Cc に、まだ口が無い。** 委託のテンプレートは各自の Nexus の側に移す決まりで、C++ 版の Cc は、子会社が持つ写しを読むだけである。 想定する口: `PUT /v1/subsidiaries/:id/delegations/:call_name`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `target_provider` | `claude` `codex` `codex-sdk` `gemini` `agy` `grok` `gemma4-12` | 必須 | 入力欄「AI の種類」 |
| `title` | 文字、200 文字まで | 任意 | 入力欄「題名」 |
| `description` | 文字、2000 文字まで | 任意 | 入力欄「説明」 |
| `model` | 文字、200 文字まで | 任意 | 入力欄「モデル」 |
| `prompt_template` | 文字、50000 文字まで | 任意 | 入力欄「頼む文」 |
| `default_cwd` | 文字、1000 文字まで | 任意 | 入力欄「作業フォルダ」 |
| `project` | 文字、120 文字まで | 任意 | 入力欄「プロジェクト」 |
| `emoji` | 文字、20 文字まで | 任意 | 入力欄「絵文字」 |
| `id` | 文字 | 必須 | `{$props.id}` |
| `call_name` | 文字、200 文字まで | 必須 | `{call_name}`、入力欄「呼び名」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `not_found`: 見つかりません。
- `invalid_call_name`: 呼び名の形が違います。
- `invalid_body`: 入れた中身の形が違います。

### `subsidiaries.set-default-task`

子会社の既定の委託を決める。段は `human`。使うパーツ: `subsidiary-task-list`

**C++ の Cc に、まだ口が無い。** 委託のテンプレートは各自の Nexus の側に移す決まりで、C++ 版の Cc は、子会社が持つ写しを読むだけである。 想定する口: `POST /v1/subsidiaries/:id/delegations/:call_name/default`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字 | 必須 | `{$props.id}` |
| `call_name` | 文字、200 文字まで | 必須 | `{call_name}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `not_found`: 見つかりません。
- `delegation_not_found`: その委託は見つかりません。

### `subsidiaries.remove-task`

子会社の委託を消す。段は `human`。行う前に確かめる。使うパーツ: `subsidiary-task-list`

**C++ の Cc に、まだ口が無い。** 委託のテンプレートは各自の Nexus の側に移す決まりで、C++ 版の Cc は、子会社が持つ写しを読むだけである。 想定する口: `DELETE /v1/subsidiaries/:id/delegations/:call_name`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字 | 必須 | `{$props.id}` |
| `call_name` | 文字、200 文字まで | 必須 | `{call_name}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `not_found`: 見つかりません。

### `subsidiaries.copy-task`

委託のテンプレートを、子会社の物として写す。段は `human`。使うパーツ: `subsidiary-task-add`

**C++ の Cc に、まだ口が無い。** 委託のテンプレートは各自の Nexus の側に移す決まりで、C++ 版の Cc は、子会社が持つ写しを読むだけである。 想定する口: `POST /v1/subsidiaries/:id/delegations/clone`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `call_name` | 文字、200 文字まで | 必須 | 入力欄「写す元のテンプレート」 |
| `is_default` | 真偽 | 任意 | 入力欄「既定にする」 |
| `id` | 文字 | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `not_found`: 見つかりません。
- `template_not_found`: そのテンプレートは見つかりません。

### `session-talk.start`

新しいセッションを起こす。段は `human`。行う前に確かめる。使うパーツ: `subsidiary-launch`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、各自の Nexus の側で始める。作業を頼む時は「依頼窓口」を使う。 想定する口: `POST /v1/admin/spawn-session`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `template` | 文字、200 文字まで | 任意 | 入力欄「委託のテンプレート」 |
| `provider` | `claude` `codex` `gemini` `agy` `grok` `gemma4-12` | 任意 | 入力欄「AI の種類」 |
| `project` | 文字、100 文字まで | 任意 | 入力欄「プロジェクト」 |
| `cwd` | 文字、1000 文字まで | 任意 | 入力欄「作業フォルダ」 |
| `branch` | 文字、300 文字まで | 任意 | 入力欄「枝」 |
| `worktree` | 真偽 | 任意 | 入力欄「別の作業フォルダを使う」 |
| `prompt` | 文字、20000 文字まで | 任意 | 入力欄「初めに頼む文」 |
| `inject_prompt` | 真偽 | 任意 | 入力欄「テンプレートの文も入れる」 |
| `mode` | `tab` `window` | 任意 | 入力欄「開き方」 |
| `subsidiary_id` | 文字、120 文字まで | 任意 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `invalid_body`: 入れた中身の形が違います。
- `not_found`: 見つかりません。

args はひな形の引数、options は実行時の設定で、どちらも欄の名前がひな形で決まる ({名前: 値})。宣言の画面からは渡さない。

## 移る先

`#subsidiaries`、`#subsidiary`、`#subsidiary-notices`、`#subsidiary-people`、`#subsidiary-teams`、`/subsidiaries`
