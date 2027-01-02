# 辞書を直す提案 (`dictionary-changes`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

各自の Nexus から出た、スキルや決まりを直す提案です。

開く所: `/ui#dictionary-changes`

必須パーツ:

- `change-list`: 待っている提案を見つけます。

## 読む

### `changes.list`

辞書の更新の提案。段は `read`。使うパーツ: `change-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `state` | `pending` `accepted` `rejected` `all` | 任意 | `{$state.state}` |
| `kind` | `skill` `memory` `rule` `inject` | 任意 | `{$state.kind}` |
| `limit` | 整数、1 から 500 | 任意 | `200` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `proposals[].baseVersion` | 文字 (空あり) | 必ず |
| `proposals[].id` | 文字 | 必ず |
| `proposals[].key` | 文字 | 必ず |
| `proposals[].kind` | `skill` `memory` `rule` `inject` | 必ず |
| `proposals[].outdated` | 真偽 | 必ず |
| `proposals[].proposedAt` | ISO 8601 の時刻 | 必ず |
| `proposals[].reason` | 文字 | 必ず |
| `proposals[].siteId` | 文字 | 必ず |
| `proposals[].state` | `pending` `accepted` `rejected` | 必ず |

1 件も無い時: 「見られる提案はありません。」

断り:

- `nexus_proposals_unavailable`: この Cc では、辞書を直す提案を使えません。

## 移る先

`#dictionary`、`#dictionary-change`、`#dictionary-changes`
