# ルールを直した記録 (`rule-log`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#rule-log`。Cc の画面でだけ開ける

必須パーツ:

- `rule-change-log`: いつ、だれが直したかを調べます。

## 読む

### `chat-rules.log`

ルールを足した・直した・外した記録。段は `read`。使うパーツ: `rule-change-log`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `limit` | 整数、1 から 200 | 任意 | `200` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `logs[].action` | 文字 | 必ず |
| `logs[].actor` | 文字 (空あり) | 必ず |
| `logs[].detail` | 文字 (空あり) | 必ず |
| `logs[].id` | 整数 | 必ず |
| `logs[].rule_id` | 文字 (空あり) | 必ず |
| `logs[].ts` | 時刻 (秒) | 必ず |

1 件も無い時: 「記録はありません。」

## 移る先

`#patrol`、`#patrol-defaults`、`#patrol-runs`、`#rule`、`#rule-log`、`#rule-new`、`#rules`
