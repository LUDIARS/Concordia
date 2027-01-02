# メモリとスキルの整理 (`library`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

置き場ごとのメモリとスキルを見直し、使わない物を退避します。C++ 版の Cc は各自の PC を読まないので、組織の辞書のスキルだけを出し、退避と整理は動きません。

開く所: `/ui#library`。Cc の画面でだけ開ける

必須パーツ:

- `library-summary`: 多すぎる物と、目次からもれた物に気付きます。
- `library-places`: 見直す置き場を選びます。

## 読む

### `library.list`

メモリとスキルの置き場と、その中身の一覧。段は `read`。使うパーツ: `library-places`、`library-summary`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `findings[].level` | `warn` `info` | 必ず |
| `findings[].message` | 文字 | 必ず |
| `sources[].blocks` | 並び | 必ず |
| `sources[].id` | 文字 | 必ず |
| `sources[].indexBytes` | 整数 | 無い時がある |
| `sources[].indexLineCount` | 整数 | 無い時がある |
| `sources[].kind` | `memory` `skill` | 必ず |
| `sources[].label` | 文字 | 必ず |
| `sources[].sourceKind` | `central-memory` `project-memory` `global-skill` `project-skill` | 必ず |
| `summary` | 組 | 必ず |
| `summary.memoryBlocks` | 整数 | 必ず |
| `summary.skillBlocks` | 整数 | 必ず |
| `summary.totalBytes` | 整数 | 必ず |
| `summary.totalSources` | 整数 | 必ず |

1 件も無い時: 「気になる所はありません。」、「置き場がありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

C++ 版の Cc は、各自の PC を読まない。返すのは、組織の辞書にあるスキルだけ。

## 移る先

`#library-place`
