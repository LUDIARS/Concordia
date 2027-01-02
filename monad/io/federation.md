# 拠点 (`federation`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

この Cc につながる、各自の Nexus の一覧です。組織の会社の一覧とは別の物です。

開く所: `/ui#federation`。Cc の画面でだけ開ける

必須パーツ:

- `federation-site-list`: どの拠点が切れているかを見て、要らない拠点を止めます。

## 読む

### `federation.sites`

登録してある拠点と、つながっているか。段は `read`。使うパーツ: `federation-site-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `sites[].connection` | `online` `offline` | 必ず |
| `sites[].last_seen_at` | 時刻 (秒) (空あり) | 必ず |
| `sites[].name` | 文字 (空あり) | 必ず |
| `sites[].revoked_at` | 時刻 (秒) (空あり) | 必ず |
| `sites[].scope` | 文字 | 無い時がある |
| `sites[].site_id` | 文字 | 必ず |
| `sites[].site_version` | 文字 (空あり) | 必ず |
| `sites[].status` | `active` `revoked` | 必ず |

1 件も無い時: 「登録した拠点はまだありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `federation_unavailable`: この Cc は拠点の接続を受けていません。

## 行う

### `federation.revoke-site`

拠点のトークンを失効させ、つながっていれば切る。段は `human`。行う前に確かめる。使うパーツ: `federation-site-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `site_id` | 文字、64 文字まで | 必須 | `{site_id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `admin_token_not_configured`: この Cc には管理トークンが設定されていないので、変えられません。
- `admin_token_mismatch`: 管理トークンが違います。
- `site_not_found_or_already_revoked`: その拠点は無いか、もう失効しています。
- `federation_unavailable`: この Cc は拠点の接続を受けていません。

### `federation.add-site`

拠点を登録し、トークンを出す。平文はこの答えにだけ出る。段は `human`。使うパーツ: `federation-site-add`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `site_id` | 文字、64 文字まで | 必須 | 入力欄「拠点の ID」 |
| `name` | 文字、200 文字まで | 任意 | 入力欄「名前」 |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `site_id` | 文字 | 必ず |
| `token` | 文字 | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `admin_token_not_configured`: この Cc には管理トークンが設定されていないので、変えられません。
- `admin_token_mismatch`: 管理トークンが違います。
- `site_exists`: その ID の拠点はもうあります。
- `federation_unavailable`: この Cc は拠点の接続を受けていません。

トークンの平文は、この答えに 1 度だけ出る。画面は、行った人に見せるだけで、どこにも残さない。

## 移る先

`#joins`、`/federation`
