# 外部エージェントへの指令 (`agent-instructions`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

dots・Duet・Muse・Grok・Gemini へ出した指令の、新しい 50 件です。C++ 版では、この記録を画面から読む口がまだありません。

開く所: `/ui#agent-instructions`。Cc の画面でだけ開ける

必須パーツ:

- `instruction-list`: 出した指令が受け取られ、答えが返ったかを見ます。

## 読む

### `agent-instructions.history`

外部エージェントへ出した指令と、受領と回答 (新しい順)段は `read`。使うパーツ: `instruction-list`

**C++ の Cc に、まだ口が無い。** C++ 版の指令の記録は、同じ機械の道具だけが読む別の入口にあり、画面の口からは読めない。 想定する口: `GET /v1/instructions/history`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `agent` | `dots` `duet` `muse` `grok` `gemini` | 任意 | `{$state.agent}` |
| `status` | `pending` `acked` `done` `failed` | 任意 | `{$state.status}` |
| `limit` | 整数 | 任意 | `50` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `instructions[].ackedAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `instructions[].agent` | `dots` `duet` `muse` `grok` `gemini` | 必ず |
| `instructions[].body` | 文字 | 必ず |
| `instructions[].createdAt` | ISO 8601 の時刻 | 必ず |
| `instructions[].delivery` | 組 | 無い時がある |
| `instructions[].delivery.lastSentAt` | ISO 8601 の時刻 | 無い時がある |
| `instructions[].delivery.maxSends` | 整数 | 無い時がある |
| `instructions[].delivery.sends` | 整数 | 無い時がある |
| `instructions[].finishedAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `instructions[].id` | 文字 | 必ず |
| `instructions[].params` | 形の決まらない値 | 必ず |
| `instructions[].relay` | 組 (空あり) | 無い時がある |
| `instructions[].relay.announce` | 組 (空あり) | 無い時がある |
| `instructions[].relay.announce.delivered` | 整数 | 無い時がある |
| `instructions[].relay.announce.duplicate` | 真偽 | 無い時がある |
| `instructions[].relay.announce.failed` | 整数 | 無い時がある |
| `instructions[].relay.announce.tabula` | `posted` `failed` (空あり) | 無い時がある |
| `instructions[].relay.announce.unconfigured` | 真偽 | 無い時がある |
| `instructions[].relay.announceState` | `pending` `announcing` `delivered` `failed` `skipped` | 無い時がある |
| `instructions[].relay.attempts` | 整数 | 無い時がある |
| `instructions[].relay.error` | 文字 (空あり) | 無い時がある |
| `instructions[].relay.voluptasId` | 文字 (空あり) | 無い時がある |
| `instructions[].relay.voluptasState` | `pending` `saved` `failed` `skipped` | 無い時がある |
| `instructions[].resultDetail` | 形の決まらない値 | 必ず |
| `instructions[].resultSummary` | 文字 (空あり) | 必ず |
| `instructions[].status` | `pending` `acked` `done` `failed` | 必ず |
| `instructions[].title` | 文字 | 必ず |
| `instructions[].type` | 文字 | 必ず |

1 件も無い時: 「指令はまだありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。

今ある口は答えを data の中に入れて返す。relay は Node 版だけ、delivery は C++ 版だけが付ける。
