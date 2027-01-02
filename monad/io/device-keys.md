# 端末の鍵 (`device-keys`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

電話のウィジェットから書き込むための鍵です。管理トークンが要ります。

開く所: `/ui#device-keys`。Cc の画面でだけ開ける

必須パーツ:

- `device-key-list`: 使わない端末の鍵を失効させます。

## 読む

### `device-keys.list`

持ち主の端末の鍵の一覧。鍵の値は出ない。段は `read`。使うパーツ: `device-key-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `keys[].id` | 文字 | 必ず |
| `keys[].issued_at` | 時刻 (ミリ秒) | 必ず |
| `keys[].last_used_at` | 時刻 (ミリ秒) (空あり) | 必ず |
| `keys[].name` | 文字 | 必ず |
| `keys[].revoked_at` | 時刻 (ミリ秒) (空あり) | 必ず |

1 件も無い時: 「鍵はありません。鍵が無い間、ウィジェットからの書き込みは全部断ります。」

断り:

- `owner_device_key_unavailable`: 端末の鍵を、いま読めません。
- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

## 行う

### `device-keys.issue`

持ち主の端末の鍵を作る。平文はこの答えにだけ出る。段は `human`。使うパーツ: `device-key-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `name` | 文字、80 文字まで | 必須 | 入力欄「端末の名前」 |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `device_key` | 文字 | 必ず |
| `key.name` | 文字 | 必ず |

断り:

- `owner_device_key_unavailable`: 端末の鍵を、いま読めません。
- `launch_proposals_disabled`: この Cc では、起動の提案を受けていません。
- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `invalid_owner_device_key_input`: 端末の名前は、80 文字までで入れてください。

鍵の平文は、この答えに 1 度だけ出る。画面は、行った人に見せるだけで、どこにも残さない。

### `device-keys.revoke`

端末の鍵を失効させる。段は `human`。行う前に確かめる。使うパーツ: `device-key-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、100 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `owner_device_key_unavailable`: 端末の鍵を、いま読めません。
- `launch_proposals_disabled`: この Cc では、起動の提案を受けていません。
- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `owner_device_key_not_found`: この鍵は見つかりません。

## 移る先

`/control`
