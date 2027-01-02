# LINE の中継 (`settings-line`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

1 つの LINE のチャネルを、いくつものサービスで使います。発言は、紐付けと呼びかけの言葉で振り分けます。

開く所: `/ui#settings-line`。Cc の画面でだけ開ける

必須パーツ:

- `line-channels`: LINE からの知らせを受け取れるかを確かめます。
- `line-services`: どのサービスに、どの言葉で回すかを決めます。
- `line-talks`: どのトークが、どのサービスにつながっているかを見ます。

## 読む

### `line-relay.channels`

LINE のチャネル。秘密は、あるかどうかだけ。段は `read`。使うパーツ: `line-channels`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `channels[].channel_access_token_set` | 真偽 | 必ず |
| `channels[].channel_secret_set` | 真偽 | 必ず |
| `channels[].name` | 文字 | 必ず |
| `channels[].services` | 文字の並び | 必ず |
| `channels[].webhook_path` | 文字 | 必ず |

1 件も無い時: 「チャネルはありません。設定の「LINE webhook サービス」に登録すると出ます。」

断り:

- `line_webhook_unavailable`: この Cc では、LINE の中継を動かしていません。

### `line-relay.services`

LINE の発言を回すサービス。段は `read`。使うパーツ: `line-services`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `services[].channel` | 文字 | 必ず |
| `services[].enabled` | 真偽 | 必ず |
| `services[].keywords` | 文字の並び | 必ず |
| `services[].name` | 文字 | 必ず |
| `services[].push_enabled` | 真偽 | 必ず |
| `services[].push_token_set` | 真偽 | 必ず |
| `services[].relay_token_set` | 真偽 | 必ず |

1 件も無い時: 「サービスはありません。設定の「LINE webhook サービス」に登録すると出ます。」

断り:

- `line_webhook_unavailable`: この Cc では、LINE の中継を動かしていません。

### `line-relay.links`

LINE のトークとサービスの紐付け。段は `read`。使うパーツ: `line-talks`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `links[].channel` | 文字 | 必ず |
| `links[].id` | 整数 | 必ず |
| `links[].is_default` | 真偽 | 必ず |
| `links[].service` | 文字 | 必ず |
| `links[].talk_id_prefix` | 文字 | 必ず |
| `links[].talk_kind` | `group` `room` `user` `unknown` | 必ず |

1 件も無い時: 「紐付けはまだありません。トークで「つなぐ」とコードを送ると、つながります。」

断り:

- `line_webhook_unavailable`: この Cc では、LINE の中継を動かしていません。

## 行う

### `line-relay.clear-channel-secret`

チャネルの秘密を消す。段は `human`。行う前に確かめる。使うパーツ: `line-channels`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `channel` | 文字、200 文字まで | 必須 | `{name}` |
| `field` | 文字、64 文字まで | 必須 | `channel_secret`、`channel_access_token` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `unknown_channel`: このチャネルは、もう登録されていません。

### `line-relay.switch-push`

サービスから LINE への送信を入れる・切る。段は `human`。行う前に確かめる。使うパーツ: `line-services`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `service` | 文字、200 文字まで | 必須 | `{name}` |
| `enabled` | 真偽 | 必須 | `true`、`false` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `unknown_service`: このサービスは、もう登録されていません。

### `line-relay.issue-push-token`

サービスから LINE へ送るためのトークンを作る。値はこの答えにだけ出る。段は `human`。行う前に確かめる。使うパーツ: `line-services`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `service` | 文字、200 文字まで | 必須 | `{name}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `push_token` | 文字 | 必ず |

断り:

- `unknown_service`: このサービスは、もう登録されていません。

値は、この答えに 1 度だけ出る。画面は、行った人に見せるだけで、どこにも残さない。

### `line-relay.clear-push-token`

サービスから LINE へ送るためのトークンを消す。段は `human`。行う前に確かめる。使うパーツ: `line-services`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `service` | 文字、200 文字まで | 必須 | `{name}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `unknown_service`: このサービスは、もう登録されていません。

### `line-relay.set-keywords`

サービスの呼びかけの言葉を入れ替える。段は `human`。行う前に確かめる。使うパーツ: `line-services`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `keywords` | 文字の並び | 必須 | 入力欄「残す言葉」、`{$input.keywords}` |
| `service` | 文字、200 文字まで | 必須 | `{name}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `unknown_service`: このサービスは、もう登録されていません。
- `invalid_keywords`: 呼びかけの言葉の形が違います。
- `targets_setting_unreadable`: LINE のサービスの設定が読めないので、書き換えませんでした。

### `line-relay.clear-relay-token`

サービスの中継トークンを消す。段は `human`。行う前に確かめる。使うパーツ: `line-services`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `service` | 文字、200 文字まで | 必須 | `{name}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `unknown_service`: このサービスは、もう登録されていません。

### `line-relay.set-default`

そのトークの、ふだんの相手にする。段は `human`。行う前に確かめる。使うパーツ: `line-talks`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、15 文字まで | 必須 | `{id\|truncate:15}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `unknown_link`: この紐付けは、もうありません。

### `line-relay.unlink`

トークとサービスの紐付けを解く。段は `human`。行う前に確かめる。使うパーツ: `line-talks`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、15 文字まで | 必須 | `{id\|truncate:15}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `unknown_link`: この紐付けは、もうありません。

## 移る先

`#settings`、`#settings-discord-relay`、`/settings`
