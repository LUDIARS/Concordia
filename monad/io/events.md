# イベントログ (`events`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#events`

必須パーツ:

- `event-log`: 留守の間に何が起きたかを、新しい順に見ます。
- `event-sources`: 出ていない出来事があるかを確かめます。

## 読む

### `events.list`

出来事の一覧 (走行の始まりと終わり・PR のマージ・サービスの停止と復帰・カード・ループの段・AI の制止)。after に前の cursor を渡すと、その後の分だけ。段は `read`。使うパーツ: `event-log`、`event-sources`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `limit` | 整数、1 から 200 | 任意 | `100` |
| `after` | 文字、60 文字まで | 任意 | 前の答えの cursor |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `continued` | 真偽 | 必ず |
| `cursor` | 文字 | 必ず |
| `events` | 並び | 必ず |
| `events[].at` | 時刻 (ミリ秒) | 必ず |
| `events[].exact` | 真偽 | 必ず |
| `events[].group` | 形の決まらない値 | 無い時がある |
| `events[].id` | 文字 | 必ず |
| `events[].kind` | `session.started` `session.ended` `session.lost` `pr.merged` `service.stopped` `service.unreachable` `service.recovered` `card.raised` `card.closed` `loop.moved` `guard.denied` `guard.warned` | 必ず |
| `events[].origin` | `nexus` `cloud` `github` `revisor` `excubitor` `hub` `cards` `loops` `hooks` | 必ず |
| `events[].subject` | 文字 | 必ず |
| `events[].title` | 文字 (空あり) | 必ず |
| `more` | 真偽 | 必ず |
| `sources[].origin` | `nexus` `cloud` `github` `revisor` `excubitor` `hub` `cards` `loops` `hooks` | 必ず |
| `sources[].state` | `on` `off` `not_granted` `not_yours` `unreadable` | 必ず |

1 件も無い時: 「当たる出来事はありません。」、「全部の出どころを読めています。」

断り:

- `event_feed_unavailable`: この Cc は出来事を記録していません。
