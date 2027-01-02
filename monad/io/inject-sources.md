# 差し込みの文 (`inject-sources`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

セッションと委託の始まりに、AI へ渡す文の全部です。いつも渡す文に、条件に合う文が足されます。

開く所: `/ui#inject-sources`。Cc の画面でだけ開ける

必須パーツ:

- `inject-source-list`: 直したい文を探します。

## 読む

### `inject-sources.list`

差し込みの文の一覧 (本文は無い)段は `read`。使うパーツ: `inject-source-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `sources[].apply_when` | 文字 | 無い時がある |
| `sources[].group` | 形の決まらない値 | 無い時がある |
| `sources[].id` | 文字 | 必ず |
| `sources[].label` | 文字 | 必ず |
| `sources[].scope_kind` | `basic` `extension` | 無い時がある |
| `sources[].size` | 形の決まらない値 | 無い時がある |
| `sources[].source_path` | 文字 | 無い時がある |
| `sources[].workflow` | `session` `delegation` `rules` | 必ず |
| `workflows` | 並び | 必ず |
| `workflows[].id` | 文字 | 必ず |
| `workflows[].label` | 文字 | 必ず |

1 件も無い時: 「当たる文はありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

## 移る先

`#harness-rules`、`#inject-manuals`、`#inject-source`、`#use-cases`
