# 管制 (`home`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

自分を待っている判断と、起きた事だけを見ます。

開く所: `/ui#home`、メニューにある

必須パーツ:

- `card-list`: 自分を待っている判断と作業を、急ぎから順に見ます。
- `event-log`: 留守の間に何が起きたかを、新しい順に見ます。

## 読む

### `cards.list`

管制カード (人の判断と作業) の一覧。段は `read`。使うパーツ: `card-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `state` | `open` `closed` `all` `discarded` | 任意 | `open` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `cards` | 並び | 必ず |
| `cards[].answer.kind` | `text` `options` `none` | 必ず |
| `cards[].answer.options[].confirm` | 文字 | 無い時がある |
| `cards[].answer.options[].label` | 文字 | 無い時がある |
| `cards[].answer.who` | 文字 | 無い時がある |
| `cards[].answer.why` | 文字 | 無い時がある |
| `cards[].assignee` | 文字 (空あり) | 必ず |
| `cards[].card_kind` | `human_judgment` `human_action` | 必ず |
| `cards[].human_action` | 文字 (空あり) | 必ず |
| `cards[].id` | 文字 | 必ず |
| `cards[].link` | 文字 (空あり) | 必ず |
| `cards[].priority` | `high` `normal` `low` | 必ず |
| `cards[].project` | 文字 (空あり) | 必ず |
| `cards[].raised_at` | 時刻 (ミリ秒) | 必ず |
| `cards[].remind_at` | ISO 8601 の時刻 (空あり) | 必ず |
| `cards[].summary` | 文字 | 必ず |

1 件も無い時: 「人の判断や作業が要るカードはありません。」

### `events.list`

出来事の一覧 (走行の始まりと終わり・PR のマージ・サービスの停止と復帰・カード・ループの段・AI の制止)。after に前の cursor を渡すと、その後の分だけ。段は `read`。使うパーツ: `event-log`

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

1 件も無い時: 「当たる出来事はありません。」

断り:

- `event_feed_unavailable`: この Cc は出来事を記録していません。

## 行う

### `cards.answer`

判断カードに答える。段は `human`。行う前に確かめる。使うパーツ: `card-answer`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `answer` | 文字、2000 文字まで | 必須 | 入力欄「答え」、`{label}` |
| `id` | 文字、200 文字まで | 必須 | `{$props.card.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `owner_only`: 持ち主本人だけができます。
- `card_not_open`: このカードはもう閉じています。
- `card_not_found`: カードが見つかりません。
- `not_nexus_card`: このカードは、元の所で片づけます。

## 移る先

`#card`、`#cards`、`#events`
