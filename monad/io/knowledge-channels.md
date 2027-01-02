# 記事を受ける場所 (`knowledge-channels`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#knowledge-channels`。Cc の画面でだけ開ける

必須パーツ:

- `knowledge-channels-edit`: どのチャンネルの記事を取り込むかを決めます。

## 読む

### `knowledge.channels`

記事を受ける場所と、自動で取り込むか。段は `read`。使うパーツ: `knowledge-channels-edit`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `autoReceive` | 真偽 | 必ず |
| `channels[].channel` | 文字 | 必ず |
| `channels[].platform` | `discord` `slack` | 必ず |
| `channels[].team` | 文字 | 必ず |

1 件も無い時: 「受ける場所はまだありません。」

断り:

- `knowledge_flow_unavailable`: この Cc では、記事の取り込みを使えません。

## 行う

### `knowledge.auto-receive`

受ける場所の投稿を自動で取り込むか。段は `human`。行う前に確かめる。使うパーツ: `knowledge-channels-edit`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `enabled` | 真偽 | 必須 | `true`、`false` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `knowledge_flow_disabled`: この Cc では、記事の取り込みを切っています。

### `knowledge.watch`

記事を受ける場所を足す・外す。段は `human`。行う前に確かめる。使うパーツ: `knowledge-channels-edit`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `target` | 文字、500 文字まで | 必須 | `https://discord.com/channels/{team}/{channel}`、`{team}/{channel}`、入力欄「足すチャンネル」 |
| `enabled` | 真偽 | 必須 | `false`、`true` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `knowledge_flow_disabled`: この Cc では、記事の取り込みを切っています。

## 移る先

`#knowledge`、`#settings-discord`
