# Discord の中継 (`settings-discord-relay`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

決まったチャンネルの発言をサービスに回し、返事を元の発言への返信として出します。

開く所: `/ui#settings-discord-relay`。Cc の画面でだけ開ける

必須パーツ:

- `discord-relay-targets`: どのチャンネルを、どのサービスに回すかを見ます。

## 読む

### `discord-relay.targets`

Discord の発言を回すサービス。トークンは、あるかどうかだけ。段は `read`。使うパーツ: `discord-relay-targets`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `targets[].channel_ids` | 文字の並び | 必ず |
| `targets[].enabled` | 真偽 | 必ず |
| `targets[].name` | 文字 | 必ず |
| `targets[].relay_token_set` | 真偽 | 必ず |

1 件も無い時: 「回す先はありません。設定の「Discord チャット中継 転送先」に登録すると出ます。」

断り:

- `discord_chat_relay_unavailable`: この Cc では、Discord の中継を動かしていません。

## 行う

### `discord-relay.clear-token`

サービスの中継トークンを消す。段は `human`。行う前に確かめる。使うパーツ: `discord-relay-targets`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `target` | 文字、200 文字まで | 必須 | `{name}` |
| `field` | 文字、64 文字まで | 必須 | `relay_token` |

答えの中身は使わない。行えたかどうかだけを見る。

## 移る先

`#settings`、`#settings-line`、`/settings`
