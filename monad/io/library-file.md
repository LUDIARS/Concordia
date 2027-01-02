# メモリとスキルの中身 (`library-file`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#library-file`。Cc の画面でだけ開ける

受け取る値 (`#library-file?名前=値`): `source`、`path`、`archived`

必須パーツ:

- `library-file`: 退避してよいかを、中身を読んで決めます。

## 読む

### `library.content`

置き場の 1 つの中身。段は `read`。使うパーツ: `library-file`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `source` | 文字、300 文字まで | 必須 | `{$props.source}` |
| `path` | 文字、1000 文字まで | 必須 | `{$props.path}` |
| `archived` | `1` | 任意 | `{$props.archived}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `content` | 文字 | 必ず |
| `path` | 文字 | 必ず |
| `size_bytes` | 整数 | 必ず |
| `truncated` | 真偽 | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。
- `not found`: 見つかりません。
- `source not found`: この置き場は見つかりません。

## 移る先

`#library-place`
