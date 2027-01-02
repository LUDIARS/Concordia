# バグの報告 1 件 (`bounty-report`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#bounty-report`。Cc の画面でだけ開ける

受け取る値 (`#bounty-report?名前=値`): `id`

必須パーツ:

- `bounty-report-view`: 何が起き、どう仕分けられたかを読みます。
- `bounty-report-judge`: AI の仕分けが違う時に、判定を直します。
- `bounty-report-finish`: タスクの作り直しと、手での終わりを行います。

## 読む

### `bounty.report`

バグ報告 1 件の原文・判定・履歴。段は `read`。使うパーツ: `bounty-report-finish`、`bounty-report-judge`、`bounty-report-view`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `report` | 組 | 必ず |
| `report.actio_task_error` | 文字 (空あり) | 必ず |
| `report.actio_task_ref` | 文字 (空あり) | 必ず |
| `report.appeal.decided_at` | 時刻 (ミリ秒) (空あり) | 必ず |
| `report.appeal.reason` | 文字 (空あり) | 必ず |
| `report.appeal.requested_at` | 時刻 (ミリ秒) (空あり) | 必ず |
| `report.company` | 文字 (空あり) | 必ず |
| `report.deploy.closed_by` | 文字 (空あり) | 必ず |
| `report.deploy.code` | 文字 (空あり) | 必ず |
| `report.deploy.evidence` | 文字 (空あり) | 必ず |
| `report.deploy.hash` | 文字 (空あり) | 必ず |
| `report.deployed_at` | 時刻 (ミリ秒) (空あり) | 必ず |
| `report.duplicate_of` | 文字 (空あり) | 必ず |
| `report.events[].actor_id` | 文字 (空あり) | 必ず |
| `report.events[].actor_kind` | `ai` `human` `system` | 必ず |
| `report.events[].created_at` | 時刻 (ミリ秒) | 必ず |
| `report.events[].from_value` | 文字 (空あり) | 必ず |
| `report.events[].id` | 整数 | 必ず |
| `report.events[].kind` | 文字 | 必ず |
| `report.events[].to_value` | 文字 (空あり) | 必ず |
| `report.fix_pr` | 文字 (空あり) | 必ず |
| `report.hotfix.run_id` | 文字 (空あり) | 必ず |
| `report.hotfix.started_at` | 時刻 (ミリ秒) (空あり) | 必ず |
| `report.hotfix_eligible` | 真偽 (空あり) | 必ず |
| `report.id` | 文字 | 必ず |
| `report.intake_platform` | `discord` `session` `cocoiru` | 必ず |
| `report.needs_attention` | 文字 (空あり) | 必ず |
| `report.project` | 文字 (空あり) | 必ず |
| `report.public_summary` | 文字 (空あり) | 必ず |
| `report.public_title` | 文字 (空あり) | 必ず |
| `report.received_at` | 時刻 (ミリ秒) | 必ず |
| `report.recipient` | 文字 (空あり) | 必ず |
| `report.reporter` | 文字 | 必ず |
| `report.repro_steps` | 文字 | 必ず |
| `report.self_inflicted` | 真偽 (空あり) | 必ず |
| `report.sensitive` | 真偽 | 必ず |
| `report.severity` | `s1` `s2` `s3` `s4` (空あり) | 必ず |
| `report.status` | `received` `needs_info` `rejected` `duplicate` `accepted` `fix_pending` `fixing` `fix_submitted` `deployed` `withdrawn` | 必ず |
| `report.triage.escalated_at` | 時刻 (ミリ秒) (空あり) | 必ず |
| `report.triage.failures` | 整数 | 必ず |
| `report.verdict` | `accepted` `duplicate` `rejected` `needs_info` (空あり) | 必ず |
| `report.verdict_reason` | 文字 (空あり) | 必ず |
| `report.what_happened` | 文字 | 必ず |

1 件も無い時: 「記録はありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `bounty_unavailable`: この Cc では、バグ報告の台帳を読めません。
- `report_not_found`: この報告は見つかりません。

## 行う

### `bounty.decide-appeal`

再審を認めるか退けるかを決める。段は `human`。行う前に確かめる。使うパーツ: `bounty-report-judge`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `verdict` | `accepted` `duplicate` `rejected` | 任意 | 入力欄「新しい判定」 |
| `duplicate_of` | 文字、200 文字まで | 任意 | 入力欄「重複先の報告の ID」 |
| `reason` | 文字、1000 文字まで | 必須 | 入力欄「訳 (履歴に残ります)」 |
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |
| `uphold` | 真偽 | 必須 | `true`、`false` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `bounty_disabled`: この Cc では、バグ報告の書き込みを切ってあります。
- `report_not_found`: この報告は見つかりません。
- `no_pending_appeal`: 決定を待っている再審はありません。
- `reason_required`: 理由を書いてください。
- `transition_not_allowed`: 今の状態からは、その判定に変えられません。プロジェクトが決まっているかも確かめてください。
- `duplicate_target_invalid`: 重複先の報告が見つからないか、別のプロジェクトの報告です。
- `state_changed`: ほかの操作が先に入りました。読み直してから、もう一度行ってください。

### `bounty.judge`

報告の判定・深刻度・自己起因を変える。段は `human`。行う前に確かめる。使うパーツ: `bounty-report-judge`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `verdict` | `accepted` `duplicate` `rejected` `needs_info` | 任意 | 入力欄「判定」 |
| `duplicate_of` | 文字、200 文字まで | 任意 | 入力欄「重複先の報告の ID」 |
| `severity` | `s1` `s2` `s3` `s4` (空あり) | 任意 | 入力欄「深刻度」、`null` |
| `reason` | 文字、1000 文字まで | 必須 | 入力欄「訳 (履歴に残ります)」、`{$state.reason}` |
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |
| `self_inflicted` | 真偽 | 任意 | `true`、`false` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `bounty_disabled`: この Cc では、バグ報告の書き込みを切ってあります。
- `invalid_judgement`: 判定の中身の形が違います。
- `report_not_found`: この報告は見つかりません。
- `reason_required`: 理由を書いてください。
- `nothing_changed`: 変わる所がありません。
- `transition_not_allowed`: 今の状態からは、その判定に変えられません。プロジェクトが決まっているかも確かめてください。
- `duplicate_target_invalid`: 重複先の報告が見つからないか、別のプロジェクトの報告です。
- `state_changed`: ほかの操作が先に入りました。読み直してから、もう一度行ってください。

### `bounty.retry-task`

採用した報告のタスクを、もう一度作る。段は `human`。使うパーツ: `bounty-report-finish`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `bounty_disabled`: この Cc では、バグ報告の書き込みを切ってあります。
- `report_not_found`: この報告は見つかりません。
- `not_accepted`: 採用した報告だけ、タスクを作れます。
- `task_exists`: タスクはもうあります。

### `bounty.close`

反映を確かめた報告を閉じる。段は `human`。行う前に確かめる。使うパーツ: `bounty-report-finish`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `evidence` | 文字、1000 文字まで | 必須 | 入力欄「閉じる訳」 |
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `bounty_disabled`: この Cc では、バグ報告の書き込みを切ってあります。
- `report_not_found`: この報告は見つかりません。
- `evidence_required`: 閉じる根拠を書いてください。
- `not_closable`: 修正を待っている報告だけ、閉じられます。
- `state_changed`: ほかの操作が先に入りました。読み直してから、もう一度行ってください。

## 移る先

`#bounty`、`/bounty`
