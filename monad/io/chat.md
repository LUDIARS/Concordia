# 会話 1 件 (`chat`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

自分の Nexus で動いているセッションとの会話です。文は Nexus が持ち、Cc には残りません。

開く所: `/ui#chat`。Cc の画面でだけ開ける

受け取る値 (`#chat?名前=値`): `site`、`run`、`mark`、`sent`、`turn`

必須パーツ:

- `chat-head`: だれと話しているかと、いまの様子を見ます。
- `chat-log`: やりとりを読み、質問と許可の確認に答えます。
- `chat-send`: 次に頼む事を送ります。
- `chat-control`: 違う方へ進んでいる時に止めます。

## 読む

### `chat.peers`

話せる相手の一覧 (自分の Nexus で動いているセッションと、Cc の AI との会話)段は `read`。使うパーツ: `chat-head`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `items[].assistant` | 真偽 | 必ず |
| `items[].connected` | 真偽 | 必ず |
| `items[].observed_at` | ISO 8601 の時刻 (空あり) | 必ず |
| `items[].opened_at` | ISO 8601 の時刻 | 無い時がある |
| `items[].project` | 文字 (空あり) | 必ず |
| `items[].provider` | 文字 (空あり) | 必ず |
| `items[].run_id` | 文字 | 必ず |
| `items[].site_id` | 文字 | 必ず |
| `items[].state` | `active` `open` `idle` `waiting` `ended` `archived` `unknown` | 必ず |
| `items[].title` | 文字 (空あり) | 必ず |

1 件も無い時: 「この会話は、いまの一覧にありません。終わったか、Nexus が報告をやめています。」

断り:

- `session_chat_disabled`: この Cc では、セッションとの会話を使えません。設定で切ってあります。
- `owner_only`: 持ち主本人だけができます。

### `chat.talk`

1 つのセッションとの会話。読んでいる間だけ、Nexus から文が届く。段は `read`。使うパーツ: `chat-control`、`chat-log`、`chat-send`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `site` | 文字、200 文字まで | 必須 | `{$props.site}` |
| `run` | 文字、200 文字まで | 必須 | `{$props.run}` |
| `after` | 文字、200 文字まで | 任意 | `{$props.turn}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `closed_reason` | 文字 (空あり) | 必ず |
| `cursor` | 文字 | 必ず |
| `messages[].created_at` | 時刻 (ミリ秒) | 必ず |
| `messages[].id` | 文字 | 必ず |
| `messages[].prompt.answered` | 真偽 | 無い時がある |
| `messages[].prompt.id` | 文字 | 無い時がある |
| `messages[].prompt.multiple` | 真偽 | 無い時がある |
| `messages[].prompt.options[]` | 文字 | 無い時がある |
| `messages[].role` | `user` `assistant` `thinking` `tool` `task` `question` `permission` `system` | 必ず |
| `messages[].seq` | 整数 | 必ず |
| `messages[].text` | 文字 | 必ず |
| `messages[].tool` | 組 | 無い時がある |
| `messages[].tool.error` | 文字 (空あり) | 無い時がある |
| `messages[].tool.ok` | 真偽 (空あり) | 無い時がある |
| `status` | `connecting` `live` `unsupported` `closed` | 必ず |
| `truncated` | 真偽 | 必ず |

1 件も無い時: 「まだ文がありません。」

断り:

- `session_chat_disabled`: この Cc では、セッションとの会話を使えません。設定で切ってあります。
- `owner_only`: 持ち主本人だけができます。
- `not_found`: 見つかりません。
- `site_offline`: 自分の Nexus とつながっていません。
- `too_many_sessions`: 開いている会話が多すぎます。使わない会話を終えてください。

文は Nexus が持ち、Cc はメモリにだけ置く。読まれなくなって 30 秒たつと Cc は文を捨てるので、それより短い間で読み続ける。

### `chat.result`

送った物が届いたか。送ってから 10 分だけ残る。段は `read`。使うパーツ: `chat-sent`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `request_id` | 文字、100 文字まで | 必須 | `{$props.request}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `kind` | `send` `reply` `control` `open` | 無い時がある |
| `reason` | 文字 (空あり) | 無い時がある |
| `result` | `pending` `accepted` `rejected` `unknown` | 必ず |

断り:

- `session_chat_disabled`: この Cc では、セッションとの会話を使えません。設定で切ってあります。
- `owner_only`: 持ち主本人だけができます。
- `not_found`: 見つかりません。

## 行う

### `chat.reply`

セッションの質問と許可の確認に答える。段は `human`。行う前に確かめる。使うパーツ: `chat-message`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `site` | 文字、200 文字まで | 必須 | `{$props.site}` |
| `run` | 文字、200 文字まで | 必須 | `{$props.run}` |
| `request_id` | 文字、100 文字まで | 必須 | `{$props.number}` |
| `prompt_id` | 文字、200 文字まで | 必須 | `{$props.message.prompt.id}` |
| `choices` | 形の決まらない値 | 任意 | `[0]`、`[1]`、`[2]`、`[3]`、`[4]`、`[5]`、`[6]`、`[7]`、`[8]`、`[9]`、`[10]`、`[11]` |
| `text` | 文字、8000 文字まで | 任意 | 入力欄「ほかの答えを文で書く」 |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `requestId` | 文字 | 無い時がある |
| `request_id` | 文字 | 必ず |

断り:

- `session_chat_disabled`: この Cc では、セッションとの会話を使えません。設定で切ってあります。
- `owner_only`: 持ち主本人だけができます。
- `not_found`: 見つかりません。
- `site_offline`: 自分の Nexus とつながっていません。
- `session_ended`: このセッションは終わっています。
- `request_id_reused`: 前に送った物への返事が、まだ届いていません。少し待って読み直してから、もう一度送ってください。
- `too_many_requests`: 返事を待っている物が多すぎます。少し待ってください。

行った直後は result が pending で、届いたかどうかは chat.result で見る。requestId は、画面の部品が付ける、この 1 回だけの番号。次に送る時の request_id に使う。

### `chat.send`

セッションへ文を送る。段は `human`。使うパーツ: `chat-send`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `text` | 文字、8000 文字まで | 必須 | 入力欄「送る文」 |
| `site` | 文字、200 文字まで | 必須 | `{$props.site}` |
| `run` | 文字、200 文字まで | 必須 | `{$props.run}` |
| `request_id` | 文字、100 文字まで | 必須 | `ui-{$props.mark??$reads.talk.cursor}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `requestId` | 文字 | 無い時がある |
| `request_id` | 文字 | 必ず |

断り:

- `session_chat_disabled`: この Cc では、セッションとの会話を使えません。設定で切ってあります。
- `owner_only`: 持ち主本人だけができます。
- `not_found`: 見つかりません。
- `site_offline`: 自分の Nexus とつながっていません。
- `session_ended`: このセッションは終わっています。
- `request_id_reused`: 前に送った物への返事が、まだ届いていません。少し待って読み直してから、もう一度送ってください。
- `too_many_requests`: 返事を待っている物が多すぎます。少し待ってください。

行った直後は result が pending で、届いたかどうかは chat.result で見る。requestId は、画面の部品が付ける、この 1 回だけの番号。次に送る時の request_id に使う。

### `chat.control`

セッションの今の作業を止める (interrupt)・セッションを終える (end)段は `human`。行う前に確かめる。使うパーツ: `chat-control`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `site` | 文字、200 文字まで | 必須 | `{$props.site}` |
| `run` | 文字、200 文字まで | 必須 | `{$props.run}` |
| `request_id` | 文字、100 文字まで | 必須 | `ui-{$props.mark??$reads.talk.cursor}` |
| `action` | `interrupt` `end` | 必須 | `interrupt`、`end` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `requestId` | 文字 | 無い時がある |
| `request_id` | 文字 | 必ず |

断り:

- `session_chat_disabled`: この Cc では、セッションとの会話を使えません。設定で切ってあります。
- `owner_only`: 持ち主本人だけができます。
- `not_found`: 見つかりません。
- `site_offline`: 自分の Nexus とつながっていません。
- `session_ended`: このセッションは終わっています。
- `request_id_reused`: 前に送った物への返事が、まだ届いていません。少し待って読み直してから、もう一度送ってください。
- `too_many_requests`: 返事を待っている物が多すぎます。少し待ってください。

行った直後は result が pending で、届いたかどうかは chat.result で見る。requestId は、画面の部品が付ける、この 1 回だけの番号。次に送る時の request_id に使う。

## 移る先

`#chats`、`/chat/session/{$props.site}/{$props.run}`
