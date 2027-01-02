# リアクションの作業 (`settings-reactions`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

Discord と Slack のリアクションや、絵文字だけの投稿で、作業を始めます。

開く所: `/ui#settings-reactions`。Cc の画面でだけ開ける

必須パーツ:

- `reaction-state`: 動いているか、始められる人がいるかを見ます。
- `reaction-policies`: だれが、どこで始められるかを決めます。

## 読む

### `reactions.status`

リアクションで作業を始める機能が入か。始められる人の数。段は `read`。使うパーツ: `reaction-state`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `enabled` | 真偽 | 必ず |
| `readiness.platforms.discord.authorized_user_count` | 整数 | 必ず |
| `readiness.platforms.slack.authorized_user_count` | 整数 | 必ず |
| `readiness.status` | `disabled` `ready` `no_authorized_users` | 必ず |

断り:

- `workflow_disabled`: この Cc では、この機能を切っています。

### `reactions.policies`

動きごとの、子会社で使えるかと、要る権限。段は `read`。使うパーツ: `reaction-policies`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `actions[].action` | 文字 | 必ず |
| `actions[].defaults.capability` | `none` `session_spawn` `merge_pr` `kill_switch` `host_shell` `session_end` (空あり) | 必ず |
| `actions[].defaults.subsidiary` | 真偽 | 必ず |
| `actions[].help.label` | 文字 | 必ず |
| `actions[].help.summary` | 文字 | 必ず |
| `actions[].override.capability` | `none` `session_spawn` `merge_pr` `kill_switch` `host_shell` `session_end` | 無い時がある |
| `actions[].override.subsidiary` | 真偽 | 無い時がある |

1 件も無い時: 「当たる動きはありません。」

断り:

- `workflow_disabled`: この Cc では、この機能を切っています。

## 行う

### `reactions.switch`

リアクションで作業を始める機能を入れる・切る。段は `human`。行う前に確かめる。使うパーツ: `reaction-state`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `enabled` | 真偽 | 必須 | `true`、`false` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `reactions_disabled`: この Cc では、リアクションの設定の書き込みを開いていません。

### `reactions.set-policy`

動きごとの決まりを変える。null は初めの決まりに戻す。段は `human`。行う前に確かめる。使うパーツ: `reaction-policies`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `action` | 文字、64 文字まで | 必須 | `{action}` |
| `subsidiary` | 真偽 (空あり) | 任意 | `true`、`false`、`null` |
| `capability` | 文字 (空あり)、64 文字まで | 任意 | 入力欄「要る権限」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `reactions_disabled`: この Cc では、リアクションの設定の書き込みを開いていません。

## 移る先

`#settings`、`#settings-reaction-emoji`、`#settings-reaction-skills`、`#settings-reactions`、`/staff`
