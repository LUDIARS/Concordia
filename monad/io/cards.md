# 判断カード (`cards`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#cards`

必須パーツ:

- `card-list`: 自分を待っている判断と作業を、急ぎから順に見ます。
- `card-answer`: その場で答えるか、答えられない理由を見ます。

## 読む

### `cards.list`

管制カード (人の判断と作業) の一覧。段は `read`。使うパーツ: `card-count`、`card-list`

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

`#card`
