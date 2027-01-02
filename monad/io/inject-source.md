# 差し込みの文 1 件 (`inject-source`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

AI に渡す文です。保存すると新しい版になり、前の版にも戻せます。

開く所: `/ui#inject-source`。Cc の画面でだけ開ける

受け取る値 (`#inject-source?名前=値`): `id`、`before`

必須パーツ:

- `inject-source`: 文を直します。
- `inject-history`: 直してよくなかった時に、前の版へ戻します。

## 読む

### `inject-sources.get`

差し込みの文 1 件。段は `read`。使うパーツ: `inject-history`、`inject-source`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `source.apply_scope` | `next_startup_policy` `next_session_start` `next_delegation_launch` `next_file_read` | 必ず |
| `source.apply_when` | 文字 | 無い時がある |
| `source.content` | 文字 | 必ず |
| `source.history_version_id` | 整数 (空あり) | 必ず |
| `source.id` | 文字 | 必ず |
| `source.label` | 文字 | 必ず |
| `source.origin` | `builtin_override` `inject_manuals` `delegation_templates` `repo_file` | 必ず |
| `source.placeholders` | 文字の並び | 必ず |
| `source.required_placeholders` | 文字の並び | 必ず |
| `source.restorable` | 真偽 | 必ず |
| `source.revision` | 文字 | 必ず |
| `source.scope_kind` | `basic` `extension` | 無い時がある |
| `source.source_path` | 文字 | 無い時がある |
| `source.updated_at` | 時刻 (ミリ秒) | 無い時がある |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。
- `unknown_target`: 相手が見つかりません。

### `inject-sources.history`

差し込みの文の版の一覧 (新しい順。本文は無い)段は `read`。使うパーツ: `inject-history`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |
| `before` | 文字、20 文字まで | 任意 | `{$props.before}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `next_before` | 整数 (空あり) | 必ず |
| `pending` | 組 (空あり) | 必ず |
| `pending.created_at` | 時刻 (ミリ秒) | 無い時がある |
| `pending.operation_id` | 文字 | 無い時がある |
| `pending.status` | `pending` `uncertain` | 無い時がある |
| `versions[].change_kind` | `baseline` `external_import` `edit` `restore_default` `restore_version` `resolve_file_outcome` | 必ず |
| `versions[].created_at` | 時刻 (ミリ秒) | 必ず |
| `versions[].version_id` | 整数 | 必ず |

1 件も無い時: 「版はまだありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。
- `unknown_target`: 相手が見つかりません。

## 行う

### `inject-sources.put`

差し込みの文を直す。新しい版になる。段は `human`。行う前に確かめる。使うパーツ: `inject-source-edit`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `content` | 文字、32768 文字まで | 必須 | 入力欄「文」 |
| `id` | 文字、200 文字まで | 必須 | `{$props.source.id}` |
| `expected_revision` | 文字、64 文字まで | 必須 | `{$props.source.revision}` |
| `expected_version_id` | 整数 (空あり)、1 から 9007199254740991 | 任意 | `{$props.source.history_version_id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `source.apply_scope` | `next_startup_policy` `next_session_start` `next_delegation_launch` `next_file_read` | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `secret_in_content`: 鍵やトークンのような文字が入っているので、保存しませんでした。消してから、もう一度送ってください。
- `unknown_target`: 相手が見つかりません。
- `revision_conflict`: 開いた後に、別の所で直されています。最新の文を読み直してから、もう一度直してください。
- `file_outcome_unknown`: 前の書き込みが終わったか分からないので、直せません。先に、止まっている書き込みを片づけてください。
- `content_too_large`: 文が長すぎます。短くしてください。
- `invalid_placeholders`: 使えない変数があるか、必要な変数が抜けています。

### `inject-sources.restore-default`

差し込みの文を、初めの文に戻す。新しい版になる。段は `human`。行う前に確かめる。使うパーツ: `inject-source-edit`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.source.id}` |
| `expected_revision` | 文字、64 文字まで | 必須 | `{$props.source.revision}` |
| `expected_version_id` | 整数 (空あり)、1 から 9007199254740991 | 任意 | `{$props.source.history_version_id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `unknown_target`: 相手が見つかりません。
- `revision_conflict`: 開いた後に、別の所で直されています。最新の文を読み直してから、もう一度直してください。
- `file_outcome_unknown`: 前の書き込みが終わったか分からないので、直せません。先に、止まっている書き込みを片づけてください。
- `restore_unavailable`: これは、初めの文に戻せません。

### `inject-sources.accept-file`

書けたか分からないまま止まっているファイルを、今の中身で確定する。段は `human`。行う前に確かめる。使うパーツ: `inject-history`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |
| `operation_id` | 文字、36 文字まで | 必須 | `{$reads.history.pending.operation_id}` |
| `expected_revision` | 文字、64 文字まで | 必須 | `{$reads.one.source.revision}` |
| `expected_version_id` | 整数 (空あり)、1 から 9007199254740991 | 任意 | `{$reads.one.source.history_version_id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `unknown_target`: 相手が見つかりません。
- `revision_conflict`: 開いた後に、別の所で直されています。最新の文を読み直してから、もう一度直してください。
- `operation_not_pending`: この書き込みは、もう片づいています。

## 移る先

`#inject-sources`、`#inject-version`
