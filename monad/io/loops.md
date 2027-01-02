# ループ (`loops`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#loops`

必須パーツ:

- `loop-board`: だれの番で止まっているかを見ます。

## 読む

### `loops.list`

ワークフローのループの一覧。今の段・何周めか・だれの番か。counts は段ごとの件数だけ。段は `read`。使うパーツ: `loop-board`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `loops[].back` | 文字 | 必ず |
| `loops[].id` | 文字 | 必ず |
| `loops[].items[].condition` | `human` `late` `moving` `unknown` `resting` | 必ず |
| `loops[].items[].key` | 文字 | 必ず |
| `loops[].items[].label` | 文字 | 必ず |
| `loops[].items[].lap` | 整数 | 必ず |
| `loops[].items[].step` | 整数 (空あり) | 必ず |
| `loops[].items[].what` | 文字 | 必ず |
| `loops[].items[].who` | 文字 | 必ず |
| `loops[].lapUnit` | 文字 | 必ず |
| `loops[].steps[].label` | 文字 | 必ず |
| `loops[].title` | 文字 | 必ず |

1 件も無い時: 「いま回っている物はありません。」

断り:

- `loops_unavailable`: この Cc では、ループの見える化を動かしていません。

## 移る先

`#loop`
