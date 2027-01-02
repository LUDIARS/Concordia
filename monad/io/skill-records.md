# スキルの見張り (`skill-records`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

リポジトリに置いたスキルの中身を、書き換わるたびに記録し、危なさと育ちの点を付けます。点は 0 から 1 までです。

開く所: `/ui#skill-records`。Cc の画面でだけ開ける

必須パーツ:

- `skill-record-list`: おかしな指示が混ざったスキルに気付きます。

## 読む

### `skills.records`

リポジトリごとのスキルの今の記録と、危なさ・育ちの点。段は `read`。使うパーツ: `skill-record-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `skills[].growth_score` | 数 | 必ず |
| `skills[].id` | 整数 | 必ず |
| `skills[].line_count` | 整数 | 必ず |
| `skills[].poison_reasons` | 文字の並び | 必ず |
| `skills[].poison_score` | 数 | 必ず |
| `skills[].repo_path` | 文字 | 必ず |
| `skills[].size_bytes` | 整数 | 必ず |
| `skills[].skill_name` | 文字 | 必ず |
| `skills[].ts` | 時刻 (秒) | 必ず |

1 件も無い時: 「スキルの記録はありません。セッションのフックが、起動した時に送ってきます。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

## 移る先

`#skill-record`
