# オートループ (`settings-auto-loop`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#settings-auto-loop`

必須パーツ:

- `auto-loop-state`: 動いているか、止まっているならなぜかを見ます。
- `auto-loop-claims`: 結果の分からない作業を空けます。
- `auto-loop-sites`: どの Nexus から報告が来ているかを見ます。
- `auto-loop-scopes`: 何が対象かを見ます。

## 読む

### `auto-loop.status`

各自の Nexus が回すオートループの状況 (スイッチ・件数・止まっている理由・誰がどの作業を持っているか)段は `read`。使うパーツ: `auto-loop-claims`、`auto-loop-scopes`、`auto-loop-sites`、`auto-loop-state`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `categories[].counts.failed` | 整数 | 必ず |
| `categories[].counts.humanReply` | 整数 | 必ず |
| `categories[].counts.implementedReview` | 整数 | 必ず |
| `categories[].counts.processing` | 整数 | 必ず |
| `categories[].counts.timedOut` | 整数 | 必ず |
| `categories[].counts.waiting` | 整数 | 必ず |
| `categories[].enabled` | 真偽 | 必ず |
| `categories[].label` | 文字 | 必ず |
| `claims[].claimId` | 文字 | 必ず |
| `claims[].claimedAt` | ISO 8601 の時刻 | 必ず |
| `claims[].project` | 文字 | 必ず |
| `claims[].reference` | 文字 | 必ず |
| `claims[].releasable` | 真偽 | 必ず |
| `claims[].siteId` | 文字 | 必ず |
| `claims[].state` | `held` `unknown` | 必ず |
| `effective.reasons` | 並び | 必ず |
| `effective.reasons[].code` | 文字 | 必ず |
| `effective.reasons[].text` | 文字 | 必ず |
| `effective.running` | 真偽 | 必ず |
| `projects[].code` | 文字 | 必ず |
| `projects[].counts.failed` | 整数 | 必ず |
| `projects[].counts.humanReply` | 整数 | 必ず |
| `projects[].counts.implementedReview` | 整数 | 必ず |
| `projects[].counts.processing` | 整数 | 必ず |
| `projects[].counts.timedOut` | 整数 | 必ず |
| `projects[].counts.waiting` | 整数 | 必ず |
| `projects[].enabled` | 真偽 | 必ず |
| `projects[].project` | 文字 | 必ず |
| `reportTime` | 文字 | 必ず |
| `sites[].receivedAt` | ISO 8601 の時刻 | 必ず |
| `sites[].running` | 真偽 | 必ず |
| `sites[].siteId` | 文字 | 必ず |
| `sites[].siteName` | 文字 (空あり) | 必ず |
| `sites[].slots.limit` | 整数 | 必ず |
| `sites[].slots.used` | 整数 | 必ず |
| `sites[].stampede` | 真偽 | 必ず |
| `sites[].state` | `reporting` `unknown` | 必ず |
| `sites[].stopReasons` | 並び | 必ず |
| `sites[].stopReasons[].code` | 文字 | 必ず |
| `sites[].stopReasons[].text` | 文字 | 必ず |
| `slots.limit` | 整数 | 必ず |
| `slots.used` | 整数 | 必ず |
| `stampede` | 真偽 | 必ず |
| `tasksState` | `ready` `stale` | 必ず |
| `totals.failed` | 整数 | 必ず |
| `totals.humanReply` | 整数 | 必ず |
| `totals.implementedReview` | 整数 | 必ず |
| `totals.processing` | 整数 | 必ず |
| `totals.timedOut` | 整数 | 必ず |
| `totals.waiting` | 整数 | 必ず |

1 件も無い時: 「持っている作業はありません。」、「様子を知らせている Nexus はありません。」、「登録したプロジェクトがありません。」、「カテゴリはありません。」

断り:

- `nexus_loop_unavailable`: この Cc は、オートループの報告を受けていません。

## 行う

### `auto-loop.release`

結果の分からない作業を空けて、ほかの Nexus が取れるようにする。段は `human`。行う前に確かめる。使うパーツ: `auto-loop-claims`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `site_id` | 文字、200 文字まで | 必須 | `{siteId}` |
| `claim_id` | 文字、200 文字まで | 必須 | `{claimId}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `still_held`: 拠点がまだこの作業を持っているので、空けられません。
- `claim_not_found`: この作業は、もう空いています。

## 移る先

`#settings`
