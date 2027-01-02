# 頼んだ仕事の答え (`session-run`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#session-run`。Cc の画面でだけ開ける

受け取る値 (`#session-run?名前=値`): `id`

必須パーツ:

- `session-run-answer`: 答えの文を読み、GitHub の元の所で確かめます。

## 読む

### `session-runs.answer`

頼んだ仕事の答えの文 (残っている物だけ)段は `read`。使うパーツ: `session-run-answer`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `answer.bytes` | 整数 | 必ず |
| `answer.cut` | 真偽 | 必ず |
| `answer.text` | 文字 | 必ず |
| `evidence` | 組 (空あり) | 必ず |
| `evidence.commit` | 文字 | 無い時がある |
| `evidence.files.commit` | 文字 | 無い時がある |
| `evidence.files.ref` | 文字 | 無い時がある |
| `evidence.ref` | 文字 | 無い時がある |
| `evidence.repository` | 文字 | 無い時がある |

断り:

- `session_runs_disabled`: この Cc は、クラウドに仕事を頼む機能を使わない設定です。
- `loopback_only`: ログインした管理者だけが見られます。
- `human_only`: 人だけができます。
- `request_not_found`: その番号か合言葉の頼みはありません。打ち間違いか、期限が過ぎています。
- `answer_not_kept`: 答えの文は残っていません。
- `ledger_unavailable`: 仕事の記録を読めません。Cc の記録を確かめてください。

## 移る先

`#session-runs`
