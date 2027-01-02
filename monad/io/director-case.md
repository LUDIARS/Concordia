# 案件 1 件 (`director-case`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#director-case`

受け取る値 (`#director-case?名前=値`): `id`

必須パーツ:

- `case-detail`: 止まったわけを知るために、工程と判断の記録を全部見ます。

## 読む

### `cases.get`

案件 1 件の工程と判断。段は `read`。使うパーツ: `case-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `case` | 組 | 必ず |
| `case.created_at` | 時刻 (ミリ秒) | 必ず |
| `case.goal` | 文字 | 必ず |
| `case.project` | 文字 | 必ず |
| `case.session_id` | 文字 (空あり) | 必ず |
| `case.title` | 文字 | 必ず |
| `case.updated_at` | 時刻 (ミリ秒) | 必ず |
| `decisions[].created_at` | 時刻 (ミリ秒) | 必ず |
| `decisions[].decision` | 文字 | 必ず |
| `decisions[].facts` | 文字の並び | 必ず |
| `decisions[].facts[]` | 文字 | 必ず |
| `decisions[].human_answer` | 文字 (空あり) | 必ず |
| `decisions[].human_answered_at` | 時刻 (ミリ秒) (空あり) | 必ず |
| `decisions[].id` | 文字 | 必ず |
| `decisions[].impact` | 文字 | 必ず |
| `decisions[].instruction` | 文字 | 必ず |
| `decisions[].kind` | `design` `priority` `scope` `authority` | 必ず |
| `decisions[].options` | 文字の並び | 必ず |
| `decisions[].plan_version` | 整数 (空あり) | 必ず |
| `decisions[].question` | 文字 | 必ず |
| `steps[].delegation_run_id` | 文字 (空あり) | 必ず |
| `steps[].id` | 文字 | 必ず |
| `steps[].kind` | `plan` `decompose` `delegate` `implement` `review` `confirm` `complete` | 必ず |
| `steps[].local_pr_id` | 文字 (空あり) | 必ず |
| `steps[].sequence` | 整数 | 必ず |
| `steps[].status` | `pending` `active` `blocked` `completed` `cancelled` | 必ず |
| `steps[].task_path` | 文字 (空あり) | 必ず |
| `steps[].title` | 文字 | 必ず |
| `steps[].updated_at` | 時刻 (ミリ秒) | 必ず |

1 件も無い時: 「工程はまだありません。」、「判断の記録はありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `director_unavailable`: この Cc では、案件の記録を使えません。
- `not_found`: 見つかりません。

## 移る先

`#director`
