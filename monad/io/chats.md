# 会話 (`chats`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

Cc の AI には、様子を聞いたり作業を頼んだりできます。動いている自分のセッションには、文を送れます。

開く所: `/ui#chats`。Cc の画面でだけ開ける

受け取る値 (`#chats?名前=値`): `asked`、`mark`

必須パーツ:

- `chat-peers`: 話せる相手を選びます。
- `chat-open`: Cc の AI との会話を始めます。

## 読む

### `chat.assistant`

Cc の AI との会話を、自分の Nexus に開いてもらえるか。段は `read`。使うパーツ: `chat-open`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `available` | 真偽 | 必ず |
| `sites[].connected` | 真偽 | 必ず |
| `sites[].site_id` | 文字 | 必ず |

1 件も無い時: 「自分の Nexus がありません。」

断り:

- `session_chat_disabled`: この Cc では、セッションとの会話を使えません。設定で切ってあります。
- `assistant_chat_disabled`: この Cc では、Cc の AI との会話を使えません。設定で切ってあります。
- `owner_only`: 持ち主本人だけができます。

### `chat.peers`

話せる相手の一覧 (自分の Nexus で動いているセッションと、Cc の AI との会話)段は `read`。使うパーツ: `chat-open`、`chat-peers`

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
| `items[].title` | 文字 (空あり) | 必ず |

1 件も無い時: 「開いている会話も、動いている自分のセッションもありません。」

断り:

- `session_chat_disabled`: この Cc では、セッションとの会話を使えません。設定で切ってあります。
- `owner_only`: 持ち主本人だけができます。

### `chat.result`

送った物が届いたか。送ってから 10 分だけ残る。段は `read`。使うパーツ: `chat-opening`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `request_id` | 文字、100 文字まで | 必須 | `{$props.request}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `reason` | 文字 (空あり) | 無い時がある |
| `result` | `pending` `accepted` `rejected` `unknown` | 必ず |
| `run_id` | 文字 (空あり) | 無い時がある |
| `site_id` | 文字 | 無い時がある |

断り:

- `session_chat_disabled`: この Cc では、セッションとの会話を使えません。設定で切ってあります。
- `owner_only`: 持ち主本人だけができます。
- `not_found`: 見つかりません。

## 行う

### `chat.open`

Cc の AI との会話を、自分の Nexus に開いてもらう。段は `human`。使うパーツ: `chat-open`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `request_id` | 文字、100 文字まで | 必須 | `ui-open-{$props.mark??$reads.peers.items.0.observed_at}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `requestId` | 文字 | 無い時がある |
| `request_id` | 文字 | 必ず |

断り:

- `session_chat_disabled`: この Cc では、セッションとの会話を使えません。設定で切ってあります。
- `assistant_chat_disabled`: この Cc では、Cc の AI との会話を使えません。設定で切ってあります。
- `owner_only`: 持ち主本人だけができます。
- `not_found`: 見つかりません。
- `site_offline`: 自分の Nexus とつながっていません。
- `request_id_reused`: 前に送った物への返事が、まだ届いていません。少し待って読み直してから、もう一度送ってください。
- `too_many_sessions`: 開いている会話が多すぎます。使わない会話を終えてください。
- `too_many_requests`: 返事を待っている物が多すぎます。少し待ってください。

行った直後は result が pending で、届いたかどうかは chat.result で見る。requestId は、画面の部品が付ける、この 1 回だけの番号。次に送る時の request_id に使う。

## 移る先

`#chat`
