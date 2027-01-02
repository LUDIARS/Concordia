# 個人の画面を使う人 (`front-people`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

個人の画面を使う資格を持つ人と、終わった接続の記録です。

開く所: `/ui#front-people`。Cc の画面でだけ開ける

必須パーツ:

- `front-people-list`: 人が抜けた時に、その人の資格と接続をまとめて終わらせます。
- `front-ended`: つながりが切れたわけを調べます。

## 読む

### `fronts.list`

個人の画面の登録・接続・下書きと、資格を持つ人。段は `read`。使うパーツ: `front-connector`、`front-draft-history`、`front-ended`、`front-people-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `connections[].id` | 文字 | 必ず |
| `connections[].lastSeenAt` | ISO 8601 の時刻 | 必ず |
| `connections[].name` | 文字 | 必ず |
| `connections[].origin` | 文字 (空あり) | 必ず |
| `connections[].page` | 文字 (空あり) | 必ず |
| `connections[].user` | 文字 | 必ず |
| `connector` | 組 | 必ず |
| `connector.clientId` | 文字 | 必ず |
| `connector.url` | 文字 | 必ず |
| `drafts[].body.project` | 形の決まらない値 | 必ず |
| `drafts[].body.title` | 形の決まらない値 | 必ず |
| `drafts[].createdAt` | ISO 8601 の時刻 | 必ず |
| `drafts[].decidedAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `drafts[].decidedBy` | 文字 (空あり) | 必ず |
| `drafts[].id` | 文字 | 必ず |
| `drafts[].name` | 文字 (空あり) | 必ず |
| `drafts[].rev` | 整数 (空あり) | 必ず |
| `drafts[].state` | `open` `adopted` `declined` | 必ず |
| `drafts[].uid` | 文字 (空あり) | 必ず |
| `drafts[].user` | 文字 | 必ず |
| `ended[].connectedAt` | ISO 8601 の時刻 | 必ず |
| `ended[].endedAt` | ISO 8601 の時刻 | 必ず |
| `ended[].id` | 文字 | 必ず |
| `ended[].name` | 文字 (空あり) | 必ず |
| `ended[].reason` | 文字 | 必ず |
| `ended[].user` | 文字 | 必ず |
| `me` | 文字 (空あり) | 必ず |
| `people[].lastUsedAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `people[].passes` | 整数 | 必ず |
| `people[].user` | 文字 | 必ず |

1 件も無い時: 「いません。」、「いまつながっている画面はありません。」、「ありません。」

断り:

- `not_found`: 見つかりません。

## 行う

### `fronts.revoke-person`

人の資格を全部取り消し、接続も切る。段は `human`。行う前に確かめる。使うパーツ: `front-people-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `user` | 文字、200 文字まで | 必須 | `{user}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `ended` | 整数 | 必ず |

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。

## 移る先

`#fronts`
