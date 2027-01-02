# ループ 1 件 (`loop`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

選んだ物の、前の周と段の移りを見ます。

開く所: `/ui#loop`

受け取る値 (`#loop?名前=値`): `workflow`、`key`

必須パーツ:

- `loop-rows`: 人を待っている物や、遅れている物を選びます。
- `loop-detail`: 前の周と比べて、どこで止まっているかを見ます。

## 読む

### `loops.show`

1 件のループの、前の周と段の移り。段は `read`。使うパーツ: `loop-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `workflow` | 文字、40 文字まで | 必須 | `{$props.workflow}` |
| `key` | 文字、500 文字まで | 必須 | `{$props.key}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `item.condition` | `human` `late` `moving` `unknown` `resting` | 必ず |
| `item.dueAt` | 時刻 (ミリ秒) (空あり) | 必ず |
| `item.enteredAt` | 時刻 (ミリ秒) (空あり) | 必ず |
| `item.enteredExactly` | 真偽 | 必ず |
| `item.label` | 文字 | 必ず |
| `item.lap` | 整数 | 必ず |
| `item.lapCountedHere` | 真偽 | 必ず |
| `item.step` | 整数 (空あり) | 必ず |
| `item.what` | 文字 | 必ず |
| `item.who` | 文字 | 必ず |
| `laps[].endedAt` | 時刻 (ミリ秒) | 必ず |
| `laps[].number` | 整数 | 必ず |
| `laps[].startedAt` | 時刻 (ミリ秒) | 必ず |
| `recordedFrom` | 時刻 (ミリ秒) (空あり) | 必ず |
| `steps[].at` | 時刻 (ミリ秒) | 必ず |
| `steps[].code` | 文字 | 必ず |
| `steps[].lap` | 整数 | 必ず |
| `steps[].reason` | `first_seen` `advanced` `went_back` `new_lap` `changed` | 必ず |
| `workflow.back` | 文字 | 必ず |
| `workflow.lapAbout` | 文字 | 必ず |
| `workflow.lapUnit` | 文字 | 必ず |
| `workflow.source` | 文字 | 必ず |
| `workflow.steps[].label` | 文字 | 必ず |
| `workflow.steps[].next` | 文字 | 必ず |
| `workflow.title` | 文字 | 必ず |
| `workflow.warning` | 文字 | 無い時がある |

1 件も無い時: 「終わった周は、まだありません。」、「段の移りの記録は、まだありません。」

断り:

- `loops_unavailable`: この Cc では、ループの見える化を動かしていません。
- `not_found`: 見つかりません。

### `loops.list`

ワークフローのループの一覧。今の段・何周めか・だれの番か。counts は段ごとの件数だけ。段は `read`。使うパーツ: `loop-paths`、`loop-rows`、`loop-sources`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `loops[].id` | 文字 | 必ず |
| `loops[].items[].condition` | `human` `late` `moving` `unknown` `resting` | 必ず |
| `loops[].items[].enteredAt` | 時刻 (ミリ秒) (空あり) | 必ず |
| `loops[].items[].key` | 文字 | 必ず |
| `loops[].items[].label` | 文字 | 必ず |
| `loops[].items[].lap` | 整数 | 必ず |
| `loops[].items[].what` | 文字 | 必ず |
| `loops[].items[].who` | 文字 | 必ず |
| `loops[].lapUnit` | 文字 | 必ず |
| `loops[].readAt` | 時刻 (ミリ秒) (空あり) | 必ず |
| `loops[].readable` | 真偽 | 必ず |
| `loops[].title` | 文字 | 必ず |
| `loops[].used` | 真偽 | 必ず |
| `maySeeItems` | 真偽 | 必ず |
| `paths[].asides` | 並び | 必ず |
| `paths[].asides[].count` | 整数 | 必ず |
| `paths[].asides[].label` | 文字 | 必ず |
| `paths[].counts[]` | 整数 | 必ず |
| `paths[].id` | 文字 | 必ず |
| `paths[].readAt` | 時刻 (ミリ秒) (空あり) | 必ず |
| `paths[].readable` | 真偽 | 必ず |
| `paths[].steps[].label` | 文字 | 必ず |
| `paths[].title` | 文字 | 必ず |
| `paths[].used` | 真偽 | 必ず |

1 件も無い時: 「この Cc で使っているループはありません。」、「当たる物はありません。」、「この Cc で使っている物はまだありません。」、「元のデータは全部読めています。」、「全部使っています。」

断り:

- `loops_unavailable`: この Cc では、ループの見える化を動かしていません。

## 移る先

`#loop`、`#loops`
