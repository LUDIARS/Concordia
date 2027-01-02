# 個人の画面の承認 (`fronts`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

ここで確かめた画面だけが、Cc につながります。

開く所: `/ui#fronts`。Cc の画面でだけ開ける

必須パーツ:

- `front-connections`: だれが、どの画面でつないでいるかを見ます。
- `front-list`: 確かめた画面だけを承認し、要らない物を止めます。
- `front-drafts`: 個人の画面が出した下書きを、人が見てから採用します。

## 読む

### `fronts.list`

個人の画面の登録・接続・下書きと、資格を持つ人。段は `read`。使うパーツ: `front-connections`、`front-drafts`、`front-list`、`front-register`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `connections[].connectedAt` | ISO 8601 の時刻 | 必ず |
| `connections[].grants` | 文字の並び | 必ず |
| `connections[].id` | 文字 | 必ず |
| `connections[].kind` | `artifact` `site` `relay` | 必ず |
| `connections[].lastSeenAt` | ISO 8601 の時刻 | 必ず |
| `connections[].name` | 文字 | 必ず |
| `connections[].selfDeclared` | 真偽 | 必ず |
| `connections[].state` | `live` `recent` `idle` | 必ず |
| `connections[].user` | 文字 | 必ず |
| `drafts[].body` | 形の決まらない値 | 必ず |
| `drafts[].body.title` | 形の決まらない値 | 必ず |
| `drafts[].createdAt` | ISO 8601 の時刻 | 必ず |
| `drafts[].id` | 文字 | 必ず |
| `drafts[].name` | 文字 (空あり) | 必ず |
| `drafts[].problems` | 整数 | 必ず |
| `drafts[].state` | `open` `adopted` `declined` | 必ず |
| `drafts[].user` | 文字 | 必ず |
| `fronts[].grants` | 文字の並び | 必ず |
| `fronts[].id` | 文字 | 必ず |
| `fronts[].kind` | `artifact` `site` `relay` | 必ず |
| `fronts[].name` | 文字 | 必ず |
| `fronts[].origin` | 文字 (空あり) | 必ず |
| `fronts[].owner` | 文字 | 必ず |
| `fronts[].redirect` | 文字 (空あり) | 必ず |
| `fronts[].shared` | 真偽 | 必ず |
| `fronts[].state` | `waiting` `approved` `stopped` | 必ず |
| `grants` | 文字の並び | 必ず |
| `me` | 文字 (空あり) | 必ず |

1 件も無い時: 「いまつながっている画面はありません。」、「まだ登録がありません。」、「下書きはありません。」

断り:

- `not_found`: 見つかりません。

## 行う

### `connections.disconnect`

個人の画面の接続を 1 つ切る。段は `human`。使うパーツ: `front-connections`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、100 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `not_found_or_done`: もう終わっているか、見つかりません。

### `fronts.approve`

登録された画面を承認する。段は `human`。行う前に確かめる。使うパーツ: `front-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、100 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `not_found_or_done`: もう終わっているか、見つかりません。

### `fronts.key`

サーバ側のある画面の鍵を作り直す。平文はこの答えにだけ出る。段は `human`。行う前に確かめる。使うパーツ: `front-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、100 文字まで | 必須 | `{id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `key` | 文字 | 必ず |

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `not_found_or_done`: もう終わっているか、見つかりません。

鍵の平文は、この答えに 1 度だけ出る。画面は、行った人に見せるだけで、どこにも残さない。

### `fronts.stop`

画面を止め、接続を全部切る。段は `human`。行う前に確かめる。使うパーツ: `front-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、100 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `not_found_or_done`: もう終わっているか、見つかりません。

### `fronts.register`

個人の画面を登録する。承認待ちになる。段は `human`。使うパーツ: `front-register`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `name` | 文字、60 文字まで | 必須 | 入力欄「名前」 |
| `kind` | `artifact` `site` `relay` | 必須 | 入力欄「種類」 |
| `origin` | 文字、300 文字まで | 任意 | 入力欄「発信元」 |
| `redirect` | 文字、600 文字まで | 任意 | 入力欄「ログインの戻り先」 |
| `grants` | 文字の並び | 必須 | 入力欄「使わせる範囲」 |
| `shared` | 真偽 | 任意 | 入力欄「ほかの owner と admin も使えるようにする」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `too_many_fronts`: 登録できる数を超えています。使わない画面を止めてください。
- `invalid_body`: 入れた中身の形が違います。

### `drafts.adopt`

個人の画面から出たワークフローの下書きを、新しい版として保存する。段は `human`。行う前に確かめる。使うパーツ: `front-drafts`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、100 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `not_found_or_done`: もう終わっているか、見つかりません。
- `has_problems`: 直す所がある定義なので、採用できません。
- `workflows_not_open`: この Cc では、ワークフローの登録を開いていません。

### `drafts.decline`

下書きを見送る。段は `human`。使うパーツ: `front-drafts`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、100 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `not_found_or_done`: もう終わっているか、見つかりません。

## 移る先

`#front-people`
