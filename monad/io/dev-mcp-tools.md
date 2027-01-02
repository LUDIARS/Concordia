# 開発の道具 (`dev-mcp-tools`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

AI とつなぐ道具です。載っていても、つながっている、動かせるという意味ではありません。C++ 版の Cc では、組織の辞書にある物を出します。

開く所: `/ui#dev-mcp-tools`。Cc の画面でだけ開ける

必須パーツ:

- `dev-mcp-list`: 使える道具と、要る準備を調べます。

## 読む

### `dev-tools.mcp`

組織の辞書にある MCP の道具。段は `read`。使うパーツ: `dev-mcp-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `existing[].effect` | 文字 | 無い時がある |
| `existing[].mcp` | 文字 | 必ず |
| `existing[].owner` | 文字 | 無い時がある |
| `existing[].preparation` | 文字 | 無い時がある |
| `location` | 文字 | 必ず |
| `tools[].effect` | 文字 | 無い時がある |
| `tools[].mcp` | 文字 | 必ず |
| `tools[].owner` | 文字 | 無い時がある |
| `tools[].preparation` | 文字 | 無い時がある |

1 件も無い時: 「当たる道具はありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

## 移る先

`#dev-commands`、`#dev-scripts`
