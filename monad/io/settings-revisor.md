# Revisor の設定 (`settings-revisor`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#settings-revisor`。Cc の画面でだけ開ける

必須パーツ:

- `revisor-connection`: 審査に出せない時に、トークンがあるかを確かめます。

## 読む

### `revisor-link.status`

Revisor に渡すトークンがあるか。段は `read`。使うパーツ: `revisor-connection`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `workflow_token_set` | 真偽 | 必ず |

## 行う

### `revisor-link.clear`

Revisor に渡すトークンを消す。段は `human`。行う前に確かめる。使うパーツ: `revisor-connection`

渡す物は無い。

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_settings_disabled`: この Cc では、設定の書き込みを開いていません。

## 移る先

`#settings`、`/settings`
