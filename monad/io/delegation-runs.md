# 委託の走行 (`delegation-runs`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

テンプレートから頼んだ作業の様子です。C++ 版の Cc はセッションを起こさないので、ここは動きません。各自の Nexus の側にあります。

開く所: `/ui#delegation-runs`。Cc の画面でだけ開ける

必須パーツ:

- `delegation-queue`: 始まらない作業が、順番待ちなのかを見ます。
- `delegation-run-list`: 頼んだ作業がどこで動き、なぜ失敗したかを見ます。

## 読む

### `delegation.queue`

同時に動かす数と、待っている数。段は `read`。使うパーツ: `delegation-queue`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `GET /v1/delegation/queue`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `active` | 整数 | 必ず |
| `max_concurrency` | 整数 | 必ず |
| `queued` | 整数 | 必ず |

断り:

- `queue_not_configured`: 同時に動かす数の管理を使っていません。

### `delegation.runs`

委託の走行 (新しい順)段は `read`。使うパーツ: `delegation-queue`、`delegation-run-list`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `GET /v1/delegation/runs`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `limit` | 整数 | 任意 | `200` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `runs[].args.context_extra` | 文字 | 無い時がある |
| `runs[].args.cwd` | 文字 | 無い時がある |
| `runs[].args.design_path` | 文字 | 無い時がある |
| `runs[].args.repo_path` | 文字 | 無い時がある |
| `runs[].args.target_repo` | 文字 | 無い時がある |
| `runs[].args.task` | 文字 | 無い時がある |
| `runs[].call_name` | 文字 | 必ず |
| `runs[].created_at` | 時刻 (ミリ秒) | 必ず |
| `runs[].effective_model` | 文字 (空あり) | 必ず |
| `runs[].effort_level` | 文字 (空あり) | 必ず |
| `runs[].error` | 文字 (空あり) | 必ず |
| `runs[].fast_mode` | 整数 | 必ず |
| `runs[].id` | 文字 | 必ず |
| `runs[].prompt_file_path` | 文字 | 必ず |
| `runs[].queue_position` | 整数 (空あり) | 必ず |
| `runs[].sessions` | 並び | 必ず |
| `runs[].sessions[].branch` | 文字 (空あり) | 必ず |
| `runs[].sessions[].current_task` | 文字 (空あり) | 必ず |
| `runs[].sessions[].ended_at` | 時刻 (秒) (空あり) | 必ず |
| `runs[].sessions[].id` | 文字 | 必ず |
| `runs[].sessions[].provider` | 文字 | 必ず |
| `runs[].sessions[].repo_path` | 文字 | 必ず |
| `runs[].sessions[].started_at` | 時刻 (秒) | 必ず |
| `runs[].sessions[].status` | `active` `blocked` `lost` `ended` | 必ず |
| `runs[].spawn_branch` | 文字 (空あり) | 必ず |
| `runs[].spawn_cwd` | 文字 (空あり) | 必ず |
| `runs[].spawn_pid` | 整数 (空あり) | 必ず |
| `runs[].spawn_worktree_path` | 文字 (空あり) | 必ず |
| `runs[].status` | `queued` `pending` `spawned` `spawn_failed` `running` `completed` `failed` | 必ず |
| `runs[].triggered_by` | 文字 (空あり) | 必ず |

1 件も無い時: 「待っている作業はありません。」、「動いている作業はありません。」、「ひも付いたセッションはありません。」、「終わった作業はありません。」、「走行はまだありません。」

## 行う

### `delegation.set-queue`

同時に動かす数の上限を変える。0 で上限なし。段は `human`。行う前に確かめる。使うパーツ: `delegation-queue`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `PATCH /v1/delegation/queue`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `max_concurrency` | 整数 | 必須 | 入力欄「上限」 |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `max_concurrency` | 整数 | 必ず |

断り:

- `queue_not_configured`: 同時に動かす数の管理を使っていません。
- `invalid_body`: 入れた中身の形が違います。
