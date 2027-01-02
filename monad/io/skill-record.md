# スキルの記録 1 件 (`skill-record`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

点は 0 から 1 までで、大きいほど危ないか、よく育っています。

開く所: `/ui#skill-record`。Cc の画面でだけ開ける

受け取る値 (`#skill-record?名前=値`): `repo`、`skill`

必須パーツ:

- `skill-record`: いつ、どう変わったかをたどります。

## 読む

### `skills.history`

1 つのスキルの記録 (新しい順に 50 件)段は `read`。使うパーツ: `skill-record`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `repo_path` | 文字、1000 文字まで | 必須 | `{$props.repo}` |
| `skill_name` | 文字、64 文字まで | 任意 | `{$props.skill}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `history[].content_hash` | 文字 | 必ず |
| `history[].content_preview` | 文字 | 必ず |
| `history[].growth_notes` | 文字の並び | 必ず |
| `history[].growth_score` | 数 | 必ず |
| `history[].id` | 整数 | 必ず |
| `history[].line_count` | 整数 | 必ず |
| `history[].poison_reasons` | 文字の並び | 必ず |
| `history[].poison_score` | 数 | 必ず |
| `history[].repo_origin` | 文字 (空あり) | 必ず |
| `history[].repo_path` | 文字 | 必ず |
| `history[].section_count` | 整数 | 必ず |
| `history[].size_bytes` | 整数 | 必ず |
| `history[].skill_name` | 文字 | 必ず |
| `history[].source` | `setup` `self-update` `external` `hook` | 必ず |
| `history[].ts` | 時刻 (秒) | 必ず |

1 件も無い時: 「この記録はありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

## 移る先

`#skill-records`
