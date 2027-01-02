# 頼んだ仕事 (`session-runs`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

クラウドや各環境に頼んだ仕事の、新しい 200 件です。「終わった」は、中身の合格ではありません。

開く所: `/ui#session-runs`

必須パーツ:

- `session-run-list`: 終わった仕事の答えと、始まらなかったわけを見ます。

## 読む

### `session-runs.status`

クラウドのセッションで 1 回だけ動かす台帳 (世代・起動先・登録したワークフロー・最近の要求と理由)段は `read`。使うパーツ: `session-run-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `runs[].answer.problem` | 文字 | 無い時がある |
| `runs[].answer.state` | `kept` `expired` `problem` | 無い時がある |
| `runs[].createdAt` | ISO 8601 の時刻 | 必ず |
| `runs[].evidence` | 組 (空あり) | 必ず |
| `runs[].evidence.commit` | 文字 | 無い時がある |
| `runs[].evidence.files.commit` | 文字 | 無い時がある |
| `runs[].evidence.files.ref` | 文字 | 無い時がある |
| `runs[].evidence.ref` | 文字 | 無い時がある |
| `runs[].evidence.repository` | 文字 | 無い時がある |
| `runs[].finishedAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `runs[].operation` | 文字 | 必ず |
| `runs[].reason` | 文字 (空あり) | 必ず |
| `runs[].requestId` | 文字 | 必ず |
| `runs[].service` | 文字 | 必ず |
| `runs[].state` | `denied` `reserved` `launching` `claimed` `running` `succeeded` `failed` `cancelled` `expired` `unknown` | 必ず |
| `runs[].target` | 文字 | 必ず |
| `runs[].workflow.id` | 文字 | 必ず |

1 件も無い時: 「当たる仕事はありません。」

断り:

- `session_runs_disabled`: この Cc は、クラウドに仕事を頼む機能を使わない設定です。
- `loopback_only`: ログインした管理者だけが見られます。
- `ledger_unavailable`: 仕事の記録を読めません。Cc の記録を確かめてください。

## 移る先

`#session-run`
