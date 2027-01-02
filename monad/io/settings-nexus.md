# Nexus の設定 (`settings-nexus`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

各自の Nexus の設定を緩める変更は、持ち主が認めるまで効きません。

開く所: `/ui#settings-nexus`。Cc の画面でだけ開ける

受け取る値 (`#settings-nexus?名前=値`): `site`

必須パーツ:

- `nexus-approvals`: 自分の Nexus の変更を、中身を読んでから認めます。

## 読む

### `nexus-settings.list`

各自の Nexus の設定のうち、持ち主が認めるまで効かない変更と、認めた分。段は `read`。使うパーツ: `nexus-approvals`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `enabled` | 真偽 | 必ず |
| `sites[].approved` | 文字の並び | 必ず |
| `sites[].approvedAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `sites[].approved[]` | 文字 | 必ず |
| `sites[].canDecide` | 真偽 | 必ず |
| `sites[].ownerUserId` | 文字 (空あり) | 必ず |
| `sites[].request.added` | 文字の並び | 無い時がある |
| `sites[].request.added[]` | 文字 | 無い時がある |
| `sites[].request.removed` | 文字の並び | 無い時がある |
| `sites[].request.removed[]` | 文字 | 無い時がある |
| `sites[].request.requestId` | 文字 | 無い時がある |
| `sites[].request.since` | ISO 8601 の時刻 | 無い時がある |
| `sites[].request.state` | `waiting` `declined` | 無い時がある |
| `sites[].siteId` | 文字 | 必ず |
| `sites[].siteName` | 文字 | 必ず |

1 件も無い時: 「見られる Nexus はありません。」

断り:

- `nexus_settings_unavailable`: この Cc では、Nexus の設定を認められません。

## 行う

### `nexus-settings.approve`

待っている変更を認める。段は `human`。行う前に確かめる。使うパーツ: `nexus-approvals`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `site` | 文字、200 文字まで | 必須 | `{siteId}` |
| `requestId` | 文字、200 文字まで | 必須 | `{request.requestId}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `nexus_settings_disabled`: この Cc では、Nexus の設定を認める機能を切っています。
- `request_changed`: 見ている間に中身が変わりました。もう一度、中身を確かめてください。

### `nexus-settings.decline`

待っている変更を断る。段は `human`。行う前に確かめる。使うパーツ: `nexus-approvals`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `site` | 文字、200 文字まで | 必須 | `{siteId}` |
| `requestId` | 文字、200 文字まで | 必須 | `{request.requestId}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `nexus_settings_disabled`: この Cc では、Nexus の設定を認める機能を切っています。
- `request_changed`: 見ている間に中身が変わりました。もう一度、中身を確かめてください。

### `nexus-settings.revoke`

認めた分を全部取り消す。段は `human`。行う前に確かめる。使うパーツ: `nexus-approvals`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `site` | 文字、200 文字まで | 必須 | `{siteId}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `nexus_settings_disabled`: この Cc では、Nexus の設定を認める機能を切っています。
- `site_not_found`: この Nexus からは、まだ設定が届いていません。

## 移る先

`#settings`
