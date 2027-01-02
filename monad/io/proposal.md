# 提案 1 件 (`proposal`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#proposal`

受け取る値 (`#proposal?名前=値`): `id`

必須パーツ:

- `proposal-detail`: 頼む内容を全部読んでから、始めるか見送るかを決めます。

## 読む

### `proposals.list`

起動の提案の一覧。段は `read`。使うパーツ: `proposal-detail`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `proposals[].body` | 文字 | 必ず |
| `proposals[].created_at` | 時刻 (ミリ秒) | 必ず |
| `proposals[].hq_proposal_id` | 文字 (空あり) | 必ず |
| `proposals[].id` | 文字 | 必ず |
| `proposals[].issuer` | 文字 (空あり) | 必ず |
| `proposals[].kind` | `owner-task` `kaizen-fix` `agent-request` | 必ず |
| `proposals[].launch_error` | 文字 (空あり) | 必ず |
| `proposals[].project` | 文字 (空あり) | 必ず |
| `proposals[].run_note` | 文字 (空あり) | 必ず |
| `proposals[].selected_commander` | `claude` `neon` (空あり) | 必ず |
| `proposals[].selected_stages` | 文字の並び (空あり) | 必ず |
| `proposals[].state` | `pending` `site_pending` `approved` `launched` `launch_failed` `dismissed` `expired` | 必ず |
| `proposals[].task_reference` | 文字 (空あり) | 必ず |
| `proposals[].title` | 文字 | 必ず |

1 件も無い時: 「この提案は見つかりません。」

断り:

- `launch_proposal_unavailable`: 起動の提案を、いま読めません。
- `launch_proposals_disabled`: この Cc では、起動の提案を受けていません。
- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

## 行う

### `proposals.run`

提案を承認して始める。段は `human`。行う前に確かめる。使うパーツ: `proposal-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `stages` | 文字の並び | 任意 | 入力欄「行う工程」 |
| `commander` | `claude` `neon` | 必須 | 入力欄「まとめ役の AI」 |
| `note` | 文字、2000 文字まで | 任意 | 入力欄「足す指示」 |
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `launch_proposal_unavailable`: 起動の提案を、いま読めません。
- `launch_proposals_disabled`: この Cc では、起動の提案を受けていません。
- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `launch_proposal_not_found`: この提案は見つかりません。
- `launch_proposal_state_conflict`: この提案は、もう決まっています。
- `launch_brief_too_long`: 頼む内容と足す指示が長すぎます。足す指示を短くしてください。

### `proposals.dismiss`

提案を見送る。段は `human`。行う前に確かめる。使うパーツ: `proposal-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `reason` | 文字、1000 文字まで | 任意 | 入力欄「見送る理由」 |
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `launch_proposal_unavailable`: 起動の提案を、いま読めません。
- `launch_proposals_disabled`: この Cc では、起動の提案を受けていません。
- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `launch_proposal_not_found`: この提案は見つかりません。
- `launch_proposal_state_conflict`: この提案は、もう決まっています。

## 移る先

`#proposals`、`/control`
