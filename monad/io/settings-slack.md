# Slack の設定 (`settings-slack`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#settings-slack`。Cc の画面でだけ開ける

必須パーツ:

- `slack-connection`: Slack とつなぐ物がそろっているかを見て、直します。
- `slack-bot-switch`: つながらない時に、つなぎ直します。
- `slack-members`: 始めた人が招かれない時に、表を確かめます。

## 読む

### `slack-bot.status`

Slack とのつなぎの設定と、Bot の様子。秘密は、あるかどうかだけ。段は `read`。使うパーツ: `slack-bot-switch`、`slack-connection`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `app_token_set` | 真偽 | 必ず |
| `bot_token_set` | 真偽 | 必ず |
| `channel_id` | 文字 (空あり) | 必ず |
| `enabled` | 真偽 | 必ず |
| `runtime` | 組 | 必ず |
| `runtime.last_error` | 文字 (空あり) | 必ず |
| `runtime.last_status` | `not_started` `started` `restarted` `stopped` `already_running` `already_stopped` `disabled` `error` | 必ず |
| `runtime.running` | 真偽 | 必ず |
| `source.app_token` | `db` `env` `default` `none` | 必ず |
| `source.bot_token` | `db` `env` `default` `none` | 必ず |
| `source.channel_id` | `db` `env` `default` `none` | 必ず |
| `source.enabled` | `db` `env` `default` `none` | 必ず |

断り:

- `slack_admin_not_ready`: Slack の Bot の用意がまだできていません。

### `slack-bot.members`

Discord の ID から Slack の ID を引く対応表。段は `read`。使うパーツ: `slack-members`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `entries[].discord_user_id` | 文字 | 必ず |
| `entries[].slack_user_id` | 文字 | 必ず |

1 件も無い時: 「対応はまだありません。」

## 行う

### `slack-bot.start`

Slack の Bot を動かす。段は `human`。使うパーツ: `slack-bot-switch`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `status` | `started` `restarted` `stopped` `already_running` `already_stopped` `disabled` `error` | 必ず |

### `slack-bot.restart`

Slack の Bot をつなぎ直す。段は `human`。行う前に確かめる。使うパーツ: `slack-bot-switch`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `status` | `started` `restarted` `stopped` `already_running` `already_stopped` `disabled` `error` | 必ず |

### `slack-bot.stop`

Slack の Bot を止める。段は `human`。行う前に確かめる。使うパーツ: `slack-bot-switch`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `status` | `started` `restarted` `stopped` `already_running` `already_stopped` `disabled` `error` | 必ず |

### `slack-bot.save`

Slack とのつなぎの設定を変える。秘密は変えない。段は `human`。使うパーツ: `slack-connection`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `enabled` | 真偽 | 任意 | 入力欄「Slack を使う」 |
| `channel_id` | 文字 (空あり)、64 文字まで | 任意 | 入力欄「一覧を置くチャンネルの ID」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_settings_disabled`: この Cc では、設定の書き込みを開いていません。

## 移る先

`#settings`、`/settings`
