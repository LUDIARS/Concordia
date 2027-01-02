# プロジェクトごとの作業 (`work`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

各自の Nexus が報告した作業です。C++ 版の Cc には、枝と作業フォルダが届きません。題が見えるのは、自分の拠点の作業だけです。

開く所: `/ui#work`

必須パーツ:

- `work-by-project`: どのプロジェクトで、何が動き、何が止まっているかを見ます。

## 読む

### `work.repos`

プロジェクトごとの作業。段は `read`。使うパーツ: `work-by-project`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `repos[].branch` | 文字 (空あり) | 必ず |
| `repos[].detached` | 真偽 | 必ず |
| `repos[].error` | 文字 (空あり) | 必ず |
| `repos[].is_worktree` | 真偽 | 必ず |
| `repos[].name` | 文字 | 必ず |
| `repos[].on_default_branch` | 真偽 | 必ず |
| `repos[].sessions` | 並び | 必ず |
| `repos[].sessions[].branch` | 文字 (空あり) | 必ず |
| `repos[].sessions[].current_task` | 文字 (空あり) | 必ず |
| `repos[].sessions[].id` | 文字 | 必ず |
| `repos[].sessions[].status` | `active` `blocked` `lost` | 必ず |
| `repos[].updated_at` | 時刻 (秒) (空あり) | 必ず |
| `repos[].work_counts.active` | 整数 | 必ず |
| `repos[].work_counts.blocked` | 整数 | 必ず |
| `repos[].work_counts.done` | 整数 | 必ず |
| `repos[].work_counts.unknown` | 整数 | 必ず |
| `repos[].work_counts.waiting` | 整数 | 必ず |
| `repos[].worktrees` | 並び | 必ず |
| `repos[].worktrees[].branch` | 文字 (空あり) | 必ず |
| `repos[].worktrees[].is_main` | 真偽 | 必ず |
| `repos[].worktrees[].path` | 文字 | 必ず |

1 件も無い時: 「報告された作業はまだありません。」

断り:

- `nexus_work_unavailable`: この Cc では、作業の報告を受けていません。

## 移る先

`#run`、`#work-items`
