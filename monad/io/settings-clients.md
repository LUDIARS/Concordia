# クライアントの鍵 (`settings-clients`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

端末の道具と AI が使う鍵です。要る分だけを選んで渡します。人の承認が要る操作は、この鍵ではできません。

開く所: `/ui#settings-clients`。Cc の画面でだけ開ける

必須パーツ:

- `client-key-list`: 使われていない鍵を見つけて、失効させます。
- `client-key-create`: 新しい道具に、要る分だけの鍵を渡します。

## 行う

### `clients.list`

クライアントの鍵の一覧。段は `human`。使うパーツ: `client-key-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `clients[].created_at` | 時刻 (ミリ秒) | 必ず |
| `clients[].grants` | 文字の並び | 必ず |
| `clients[].id` | 文字 | 必ず |
| `clients[].last_used_at` | 時刻 (ミリ秒) (空あり) | 必ず |
| `clients[].name` | 文字 | 必ず |
| `clients[].owner_user_id` | 文字 (空あり) | 必ず |
| `clients[].revoked_at` | 時刻 (ミリ秒) (空あり) | 必ず |
| `enabled` | 真偽 | 必ず |

断り:

- `interfaces_unavailable`: この Cc では、クライアントの鍵を使えません。

### `clients.revoke`

クライアントの鍵を失効させる。段は `human`。行う前に確かめる。使うパーツ: `client-key-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `interfaces_disabled`: この Cc では、クライアントの鍵を切っています。
- `not_found`: 見つかりません。

### `clients.calls`

鍵で書いた操作の記録。段は `human`。使うパーツ: `client-key-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `limit` | 整数、1 から 500 | 任意 | `100` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `calls[].called_at` | 時刻 (ミリ秒) | 必ず |
| `calls[].name` | 文字 (空あり) | 必ず |
| `calls[].operation` | 文字 | 必ず |
| `calls[].status` | 整数 | 必ず |

断り:

- `interfaces_unavailable`: この Cc では、クライアントの鍵を使えません。

### `clients.create`

クライアントの鍵を作る。平文はこの答えにだけ出る。段は `human`。行う前に確かめる。使うパーツ: `client-key-create`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `name` | 文字、60 文字まで | 必須 | 入力欄「鍵の名前」 |
| `owner_user_id` | 文字、200 文字まで | 任意 | 入力欄「持ち主の利用者 ID」 |
| `grants` | 文字の並び | 必須 | 入力欄「できる事 (要る分だけ)」 |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `token` | 文字 | 必ず |

断り:

- `interfaces_disabled`: この Cc では、クライアントの鍵を切っています。
- `invalid_body`: 入れた中身の形が違います。

値は、この答えに 1 度だけ出る。画面は、行った人に見せるだけで、どこにも残さない。

## 移る先

`#settings`
