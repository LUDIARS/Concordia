# 返事の全文 (`operation-reply`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#operation-reply`。Cc の画面でだけ開ける

受け取る値 (`#operation-reply?名前=値`): `run`、`execution`

必須パーツ:

- `operation-reply-text`: 判断に答える前に、返事を全部読みます。

## 読む

### `ana.reply`

外のエージェントが返した文。段は `read`。使うパーツ: `operation-reply-text`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `run` | 文字、96 文字まで | 必須 | `{$props.run}` |
| `execution` | 文字、200 文字まで | 必須 | `{$props.execution}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `agent` | 文字 | 必ず |
| `at` | ISO 8601 の時刻 | 必ず |
| `done` | 真偽 | 必ず |
| `text` | 文字 | 必ず |
| `title` | 文字 | 必ず |
| `url` | 文字 | 無い時がある |

断り:

- `reply_not_found`: 返事が無いか、見る役割がありません。

## 移る先

`#operation-run`
