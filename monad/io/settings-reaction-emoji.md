# 絵文字と動き (`settings-reaction-emoji`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#settings-reaction-emoji`。Cc の画面でだけ開ける

必須パーツ:

- `reaction-emoji-map`: 絵文字に動きを割り当てます。
- `reaction-help`: 割り当てる前に、何が起きるかを読みます。

## 読む

### `reactions.policies`

動きごとの、子会社で使えるかと、要る権限。段は `read`。使うパーツ: `reaction-emoji-map`、`reaction-help`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `actions` | 並び | 必ず |
| `actions[].action` | 文字 | 必ず |
| `actions[].help.label` | 文字 | 必ず |
| `actions[].help.mode` | 文字 | 必ず |
| `actions[].help.summary` | 文字 | 必ず |

断り:

- `workflow_disabled`: この Cc では、この機能を切っています。

### `reactions.mappings`

絵文字と動きの対応。初めからの分と、足した分。段は `read`。使うパーツ: `reaction-emoji-map`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `defaults` | 組 | 必ず |
| `overrides` | 組 | 必ず |

断り:

- `workflow_disabled`: この Cc では、この機能を切っています。

## 行う

### `reactions.map`

絵文字に動きを割り当てる。段は `human`。行う前に確かめる。使うパーツ: `reaction-emoji-map`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `emoji` | 文字、32 文字まで | 必須 | 入力欄「絵文字」 |
| `action` | 文字、64 文字まで | 必須 | 入力欄「動き」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `reactions_disabled`: この Cc では、リアクションの設定の書き込みを開いていません。

### `reactions.unmap`

足した割り当てを外す。段は `human`。行う前に確かめる。使うパーツ: `reaction-emoji-map`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `emoji` | 文字、32 文字まで | 必須 | 入力欄「外す絵文字」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `reactions_disabled`: この Cc では、リアクションの設定の書き込みを開いていません。

## 移る先

`#settings`、`#settings-reaction-emoji`、`#settings-reaction-skills`、`#settings-reactions`
