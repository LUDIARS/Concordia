# カードの担当と催促 (`card-handling`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#card-handling`

必須パーツ:

- `card-handling-list`: だれが、いつまでに動くかを決めます。
- `discarded-cards`: 破棄されたカードに、まだ要る物が無いかを確かめます。

## 読む

### `cards.list`

管制カード (人の判断と作業) の一覧。段は `read`。使うパーツ: `card-handling-list`、`discarded-cards`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `state` | `open` `closed` `all` `discarded` | 任意 | `open`、`discarded` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `cards[].assignee` | 文字 (空あり) | 必ず |
| `cards[].card_group` | 文字 (空あり) | 必ず |
| `cards[].card_kind` | `human_judgment` `human_action` | 必ず |
| `cards[].discard_reason` | 文字 (空あり) | 必ず |
| `cards[].discarded_at` | 時刻 (ミリ秒) (空あり) | 必ず |
| `cards[].human_action` | 文字 (空あり) | 必ず |
| `cards[].id` | 文字 | 必ず |
| `cards[].priority` | `high` `normal` `low` | 必ず |
| `cards[].project` | 文字 (空あり) | 必ず |
| `cards[].raised_at` | 時刻 (ミリ秒) | 必ず |
| `cards[].remind_at` | ISO 8601 の時刻 (空あり) | 必ず |
| `cards[].reminder_text` | 文字 (空あり) | 必ず |
| `cards[].session_id` | 文字 (空あり) | 必ず |
| `cards[].source_kind` | 文字 | 必ず |
| `cards[].summary` | 文字 | 必ず |
| `cards[].triaged_by` | 文字 (空あり) | 必ず |

1 件も無い時: 「人の判断や作業が要るカードはありません。」、「破棄したカードはありません。」

## 行う

### `cards.triage`

カードの優先度・担当・催促を決める。段は `write`。使うパーツ: `card-handling-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `priority` | `high` `normal` `low` | 任意 | 入力欄「優先度」 |
| `assignee` | 文字、100 文字まで | 任意 | 入力欄「担当」 |
| `remind_at` | 文字、40 文字まで | 任意 | 入力欄「次の催促」 |
| `reminder_text` | 文字、400 文字まで | 任意 | 入力欄「催促の文」 |
| `group` | 文字、100 文字まで | 任意 | 入力欄「まとめ先」 |
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `card_closed`: このカードはもう閉じています。
- `not_found`: 見つかりません。

### `cards.done`

人の作業のカードを「済み」にする。段は `human`。行う前に確かめる。使うパーツ: `card-handling-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `card_closed`: このカードはもう閉じています。
- `not_found`: 見つかりません。
- `resolve_at_source`: このカードは、元の所で片づけます。

## 移る先

`#cards`、`/sessions/{session_id}`
