# プロジェクトの知らせ (`project-notices`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

配備とリリースは、別々に決めます。

開く所: `/ui#project-notices`。Cc の画面でだけ開ける

受け取る値 (`#project-notices?名前=値`): `code`

必須パーツ:

- `project-notice-editor`: 1 つのプロジェクトの知らせの設定を読みます。
- `project-deploy-notice`: 配備を、本社と子会社のどこへ知らせるかを決めます。
- `project-release-notice`: リリースを、本社と子会社のどこへ知らせるかを決めます。
- `project-notice-extra`: 配備の知らせを、ほかにどこへ送るかを決めます。

## 読む

### `projects.settings`

プロジェクトごとの設定・所属・審査の登録と、選べるチームと子会社。段は `read`。使うパーツ: `project-notice-editor`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `entries[].code` | 文字 | 必ず |
| `entries[].deploy_notification.configured` | 真偽 | 必ず |
| `entries[].deploy_notification.enabled` | 真偽 | 必ず |
| `entries[].deploy_notification.hq` | 真偽 | 必ず |
| `entries[].deploy_notification.subsidiary_ids` | 文字の並び | 必ず |
| `entries[].deploy_notification.subsidiary_scope` | `none` `operating` `all` `selected` | 必ず |
| `entries[].deploy_notify[].kind` | `discord` `slack` `cc-channel` | 必ず |
| `entries[].deploy_notify[].target` | 文字 | 必ず |
| `entries[].project` | 文字 | 必ず |
| `entries[].release_notification.configured` | 真偽 | 必ず |
| `entries[].release_notification.enabled` | 真偽 | 必ず |
| `entries[].release_notification.hq` | 真偽 | 必ず |
| `entries[].release_notification.subsidiary_ids` | 文字の並び | 必ず |
| `entries[].release_notification.subsidiary_scope` | `none` `operating` `all` `selected` | 必ず |

1 件も無い時: 「このプロジェクトは見つかりません。」、「ほかの送り先はありません。」

断り:

- `project_codes_unavailable`: この Cc では、プロジェクトの登録簿を読めません。
- `project_codes_unreadable`: プロジェクトの登録簿が壊れていて読めません。

## 行う

### `projects.update`

プロジェクトの登録・審査の決まり・知らせの先を変える。段は `human`。行う前に確かめる。使うパーツ: `project-deploy-notice`、`project-notice-extra`、`project-release-notice`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `target` | 文字、64 文字まで | 必須 | `{$props.entry.code}` |
| `deploy_notification` | 形の決まらない値 | 任意 | `{"enabled":true,"hq":true,"subsidiary_scope":"{$state.scope}","subsidiary_ids":"{$props.entry.deploy_notification.subsidiary_ids}"}`、`{"enabled":true,"hq":false,"subsidiary_scope":"{$state.scope}","subsidiary_ids":"{$props.entry.deploy_notification.subsidiary_ids}"}`、`{"enabled":false,"hq":"{$props.entry.deploy_notification.hq}","subsidiary_scope":"{$props.entry.deploy_notification.subsidiary_scope}","subsidiary_ids":"{$props.entry.deploy_notification.subsidiary_ids}"}` |
| `release_notification` | 形の決まらない値 | 任意 | `{"enabled":true,"hq":true,"subsidiary_scope":"{$state.scope}","subsidiary_ids":"{$props.entry.release_notification.subsidiary_ids}"}`、`{"enabled":true,"hq":false,"subsidiary_scope":"{$state.scope}","subsidiary_ids":"{$props.entry.release_notification.subsidiary_ids}"}`、`{"enabled":false,"hq":"{$props.entry.release_notification.hq}","subsidiary_scope":"{$props.entry.release_notification.subsidiary_scope}","subsidiary_ids":"{$props.entry.release_notification.subsidiary_ids}"}` |
| `deploy_notify` | 形の決まらない値 | 任意 | `[]`、`[{"kind":"discord","target":"discord"}]`、`[{"kind":"slack","target":"slack"}]`、`[{"kind":"discord","target":"discord"},{"kind":"slack","target":"slack"}]`、`[{"kind":"cc-channel","target":""}]`、`[{"kind":"discord","target":"discord"},{"kind":"cc-channel","target":""}]`、`[{"kind":"slack","target":"slack"},{"kind":"cc-channel","target":""}]`、`[{"kind":"discord","target":"discord"},{"kind":"slack","target":"slack"},{"kind":"cc-channel","target":""}]` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `project_codes_write_disabled`: この Cc では、プロジェクトの登録を画面から変えられません。設定で切ってあります。
- `invalid_project_code`: 入れた中身の形が違います。略称は英字で始まる 32 文字まで、GitHub の URL は https://github.com/ から始まる物だけです。
- `project_code_not_found`: このプロジェクトは登録されていません。
- `project_code_conflict`: 同じ略称・名前・フォルダ・URL のどれかが、もう登録されています。
- `repository_outside_workspace`: そのフォルダは、Cc が扱ってよい場所の外にあります。
- `invalid_git_repository`: そのフォルダは git のリポジトリではありません。
- `subsidiary_not_found`: 子会社が見つかりません。

## 移る先

`#project`、`#project-tests`、`#projects`、`/projects`
