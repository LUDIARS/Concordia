# プロジェクトの今 (`project-work`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc には、計画のステップと作業の中身がまだ届きません。

開く所: `/ui#project-work`。Cc の画面でだけ開ける

受け取る値 (`#project-work?名前=値`): `project`

必須パーツ:

- `project-sessions`: どの走行が、何をしているかを見ます。
- `card-list`: このプロジェクトで待っている判断に答えます。

## 読む

### `sessions.progress`

動いている走行ごとの、様子と作業。段は `read`。使うパーツ: `project-sessions`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `items[].branch` | 文字 (空あり) | 必ず |
| `items[].current_task` | 文字 (空あり) | 必ず |
| `items[].last_activity_at` | 時刻 (秒) (空あり) | 必ず |
| `items[].plan.desktop_plan_status` | 文字 (空あり) | 必ず |
| `items[].plan.steps[].status` | `pending` `in_progress` `completed` | 必ず |
| `items[].plan.steps[].text` | 文字 | 必ず |
| `items[].plan.work_phase.design_summary` | 文字 | 必ず |
| `items[].plan.work_phase.label` | 文字 | 必ず |
| `items[].progress.followup_rate` | 整数 (空あり) | 必ず |
| `items[].progress.steps_completed` | 整数 | 必ず |
| `items[].progress.steps_total` | 整数 | 必ず |
| `items[].progress.tasks.items[].reference` | 文字 | 無い時がある |
| `items[].progress.tasks.items[].state` | 文字 | 無い時がある |
| `items[].progress.tasks.items[].status` | 文字 | 無い時がある |
| `items[].progress.tasks.state` | `ok` `unavailable` | 必ず |
| `items[].project` | 文字 | 必ず |
| `items[].session_id` | 文字 | 必ず |
| `items[].status` | `working` `human_wait` `stalled` (空あり) | 必ず |
| `items[].status_reason` | 文字 (空あり) | 必ず |

1 件も無い時: 「このプロジェクトに、動いている走行はありません。」、「ステップはまだありません。」、「結び付いたタスクはありません。」

断り:

- `control_disabled`: この Cc では、走行の様子を受けていません。
- `nexus_unavailable`: この Cc は、拠点の Nexus からの報告を受けていません。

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

`#card`、`#overview`
