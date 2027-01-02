# 共通コマンド (`dev-commands`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

どのリポジトリでも使うコマンドです。載っていても、つながっている、動かせるという意味ではありません。C++ 版の Cc では、組織の辞書にある物を出します。

開く所: `/ui#dev-commands`。Cc の画面でだけ開ける

必須パーツ:

- `dev-command-list`: コマンドの使い方を調べます。

## 読む

### `dev-tools.commands`

組織の辞書にある共通コマンド。段は `read`。使うパーツ: `dev-command-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `commands[].description` | 文字 | 必ず |
| `commands[].name` | 文字 | 必ず |
| `commands[].usage` | 文字 | 必ず |

1 件も無い時: 「当たるコマンドはありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

## 移る先

`#dev-mcp-tools`、`#dev-scripts`
