# 起動の提案 (`proposals`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

AI の作業を始めてよいかを、人が決めます。見るにも決めるにも、管理トークンが要ります。画面の上の「管理トークン」に入れます。

開く所: `/ui#proposals`

必須パーツ:

- `proposal-list`: 返事を待っている提案を、種類ごとに見ます。

## 読む

### `proposals.list`

起動の提案の一覧。段は `read`。使うパーツ: `proposal-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `proposals[].created_at` | 時刻 (ミリ秒) | 必ず |
| `proposals[].dismiss_reason` | 文字 (空あり) | 必ず |
| `proposals[].expires_at` | 時刻 (ミリ秒) | 必ず |
| `proposals[].group` | 形の決まらない値 | 無い時がある |
| `proposals[].id` | 文字 | 必ず |
| `proposals[].issuer` | 文字 (空あり) | 必ず |
| `proposals[].kind` | `owner-task` `kaizen-fix` `agent-request` | 必ず |
| `proposals[].launch_error` | 文字 (空あり) | 必ず |
| `proposals[].launched_session_id` | 文字 (空あり) | 必ず |
| `proposals[].project` | 文字 (空あり) | 必ず |
| `proposals[].size` | 形の決まらない値 | 無い時がある |
| `proposals[].state` | `pending` `site_pending` `approved` `launched` `launch_failed` `dismissed` `expired` | 必ず |
| `proposals[].target_site_id` | 文字 (空あり) | 必ず |
| `proposals[].task_reference` | 文字 (空あり) | 必ず |
| `proposals[].title` | 文字 | 必ず |
| `proposals[].updated_at` | 時刻 (ミリ秒) | 必ず |

1 件も無い時: 「返事を待っている提案はありません。」、「ありません。」

断り:

- `launch_proposal_unavailable`: 起動の提案を、いま読めません。
- `launch_proposals_disabled`: この Cc では、起動の提案を受けていません。
- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

## 移る先

`#proposal`、`/control`
