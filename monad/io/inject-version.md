# 差し込みの文の版 (`inject-version`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#inject-version`。Cc の画面でだけ開ける

受け取る値 (`#inject-version?名前=値`): `id`、`version`

必須パーツ:

- `inject-version`: 何が変わったかを読んでから、戻すかを決めます。

## 読む

### `inject-sources.get`

差し込みの文 1 件。段は `read`。使うパーツ: `inject-version`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `source.history_version_id` | 整数 (空あり) | 必ず |
| `source.id` | 文字 | 必ず |
| `source.label` | 文字 | 必ず |
| `source.revision` | 文字 | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。
- `unknown_target`: 相手が見つかりません。

### `inject-sources.version`

差し込みの文の 1 つの版と、その前の版。段は `read`。使うパーツ: `inject-version`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |
| `version` | 文字、20 文字まで | 必須 | `{$props.version}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `parent.content` | 文字 | 無い時がある |
| `version.change_kind` | `baseline` `external_import` `edit` `restore_default` `restore_version` `resolve_file_outcome` | 必ず |
| `version.content` | 文字 | 必ず |
| `version.created_at` | 時刻 (ミリ秒) | 必ず |
| `version.revision` | 文字 | 必ず |
| `version.version_id` | 整数 | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。
- `unknown_target`: 相手が見つかりません。
- `unknown_version`: この版は見つかりません。

## 行う

### `inject-sources.restore-version`

前の版の文に戻す。新しい版になる。段は `human`。行う前に確かめる。使うパーツ: `inject-version-view`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.now.id}` |
| `version` | 文字、20 文字まで | 必須 | `{$props.then.version.version_id\|truncate:20}` |
| `expected_revision` | 文字、64 文字まで | 必須 | `{$props.now.revision}` |
| `expected_version_id` | 整数 (空あり)、1 から 9007199254740991 | 任意 | `{$props.now.history_version_id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `secret_in_content`: 鍵やトークンのような文字が入っているので、保存しませんでした。消してから、もう一度送ってください。
- `unknown_target`: 相手が見つかりません。
- `revision_conflict`: 開いた後に、別の所で直されています。最新の文を読み直してから、もう一度直してください。
- `file_outcome_unknown`: 前の書き込みが終わったか分からないので、直せません。先に、止まっている書き込みを片づけてください。
- `content_too_large`: 文が長すぎます。短くしてください。
- `invalid_placeholders`: 使えない変数があるか、必要な変数が抜けています。
- `unknown_version`: この版は見つかりません。

## 移る先

`#inject-source`
