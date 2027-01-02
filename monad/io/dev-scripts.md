# スクリプト (`dev-scripts`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

プロジェクトごとのスクリプトです。載っていても、つながっている、動かせるという意味ではありません。C++ 版の Cc では、組織の辞書にある物を出します。

開く所: `/ui#dev-scripts`。Cc の画面でだけ開ける

受け取る値 (`#dev-scripts?名前=値`): `code`

必須パーツ:

- `dev-script-pick`: プロジェクトを選びます。
- `dev-script-list`: 引数と、要る許しを調べます。

## 読む

### `dev-tools.script-projects`

スクリプトを見られるプロジェクト。段は `read`。使うパーツ: `dev-script-pick`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `projects` | 並び | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

### `dev-tools.scripts`

1 つのプロジェクトで使えるスクリプト。段は `read`。使うパーツ: `dev-script-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `code` | 文字、64 文字まで | 必須 | `{$props.code}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `scripts[].arguments` | 並び | 必ず |
| `scripts[].arguments[].name` | 文字 | 必ず |
| `scripts[].arguments[].required` | 真偽 | 必ず |
| `scripts[].description` | 文字 | 必ず |
| `scripts[].id` | 文字 | 必ず |
| `scripts[].verified` | 真偽 | 必ず |

1 件も無い時: 「当たるスクリプトはありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。
- `project_code_not_found`: このプロジェクトは登録されていません。

## 移る先

`#dev-commands`、`#dev-mcp-tools`
