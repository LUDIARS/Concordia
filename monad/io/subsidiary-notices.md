# 子会社の知らせと、見せるサービス (`subsidiary-notices`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#subsidiary-notices`。Cc の画面でだけ開ける

受け取る値 (`#subsidiary-notices?名前=値`): `id`

必須パーツ:

- `subsidiary-title`: どの子会社を見ているかを確かめます。
- `subsidiary-deploy-notices`: 配備の知らせを、どこへ、どのプロジェクトの分だけ送るかを決めます。
- `subsidiary-open-services`: 子会社に見せるサービスを選びます。

## 読む

### `subsidiaries.get`

子会社 1 件と、委託の写し・ロック・最近の依頼・チーム。段は `read`。使うパーツ: `subsidiary-deploy-notices`、`subsidiary-title`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `subsidiary` | 組 | 必ず |
| `subsidiary.deploy_notify[].enabled` | 真偽 | 必ず |
| `subsidiary.deploy_notify[].kind` | `discord` `slack` `subsidiary-channel` | 必ず |
| `subsidiary.deploy_notify[].target` | 文字 | 必ず |
| `subsidiary.deploy_notify_projects` | 文字の並び | 必ず |
| `subsidiary.display_name` | 文字 | 必ず |
| `subsidiary.id` | 文字 | 必ず |
| `subsidiary.mode` | `subsidiary` `desk` | 必ず |
| `subsidiary.name` | 文字 | 必ず |

1 件も無い時: 「送る先はありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。
- `not_found`: 見つかりません。

### `projects.list`

プロジェクトのコードの一覧。段は `read`。使うパーツ: `subsidiary-deploy-notices`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `project_codes` | 並び | 必ず |
| `project_codes[].project` | 文字 | 必ず |

断り:

- `project_codes_unavailable`: この Cc では、プロジェクトの登録簿を読めません。

### `subsidiaries.open-services`

子会社に見せている拠点とサービス。段は `read`。使うパーツ: `subsidiary-open-services`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `selection.services` | 文字の並び | 必ず |
| `selection.sites` | 文字の並び | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `service_status_unavailable`: サービスの稼働を今は読めません。
- `subsidiary_not_found`: 子会社が見つかりません。

### `subsidiaries.service-choices`

見せられる拠点と、今選んでいる拠点のサービス。段は `read`。使うパーツ: `subsidiary-open-services`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `services` | 並び | 必ず |
| `services[].code` | 文字 | 必ず |
| `services[].key` | 文字 | 必ず |
| `services[].name` | 文字 | 必ず |
| `services[].siteName` | 文字 | 必ず |
| `sites` | 並び | 必ず |
| `sites[].id` | 文字 | 必ず |
| `sites[].name` | 文字 | 必ず |

1 件も無い時: 「選べる拠点がありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `service_status_unavailable`: サービスの稼働を今は読めません。
- `subsidiary_not_found`: 子会社が見つかりません。
- `invalid_status_selection`: 選んだ拠点かサービスが、今の一覧にありません。拠点から選び直してください。

## 行う

### `subsidiaries.set-notice-projects`

配備の知らせを送るプロジェクトを決める。段は `human`。使うパーツ: `subsidiary-deploy-form`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `projects` | 文字の並び | 必須 | 入力欄「知らせるプロジェクト」 |
| `id` | 文字、200 文字まで | 必須 | `{$props.subsidiary.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `not_found`: 見つかりません。

### `subsidiaries.set-open-services`

子会社に見せる拠点とサービスを決める。段は `human`。行う前に確かめる。使うパーツ: `subsidiary-open-services`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `sites` | 文字の並び | 必須 | 入力欄「見せる拠点」、`{$reads.now.selection.sites}` |
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |
| `services` | 文字の並び | 必須 | `[]`、入力欄「見せるサービス」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `service_status_unavailable`: サービスの稼働を今は読めません。
- `subsidiary_not_found`: 子会社が見つかりません。
- `invalid_status_selection`: 選んだ拠点かサービスが、今の一覧にありません。拠点から選び直してください。

## 移る先

`#subsidiaries`、`#subsidiary`、`#subsidiary-people`、`#subsidiary-tasks`、`#subsidiary-teams`、`/subsidiaries`
