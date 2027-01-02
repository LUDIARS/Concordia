# 接続の申請 (`joins`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

クラウドなどで動く Nexus が、この Cc につなぎたいと言ってきた時に、ここで認めます。認めるまで、その Nexus には何も渡りません。

開く所: `/ui#joins`。Cc の画面でだけ開ける

必須パーツ:

- `join-requests`: 番号を人が見比べて、知っている Nexus だけを認めます。
- `join-sites`: 認めた拠点がつながっているかを見て、要らなくなれば取り消します。

## 読む

### `joins.list`

拠点からの接続の申請と、認めた拠点。確認の番号は出ない。段は `read`。使うパーツ: `join-ended`、`join-requests`、`join-sites`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `decides` | 真偽 | 必ず |
| `joins[].capacity` | 整数 (空あり) | 必ず |
| `joins[].connected` | 真偽 | 必ず |
| `joins[].createdAt` | ISO 8601 の時刻 | 必ず |
| `joins[].decidedAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `joins[].decidedBy` | 文字 (空あり) | 必ず |
| `joins[].endedAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `joins[].endedBy` | 文字 (空あり) | 必ず |
| `joins[].expiresAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `joins[].firstConnectedAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `joins[].id` | 文字 | 必ず |
| `joins[].name` | 文字 | 必ず |
| `joins[].platform` | 文字 (空あり) | 必ず |
| `joins[].replaces` | 真偽 | 必ず |
| `joins[].scope` | 文字 | 必ず |
| `joins[].siteId` | 文字 | 必ず |
| `joins[].state` | `pending` `approved` `claimed` `denied` `cancelled` `expired` `unused` `replaced` `revoked` | 必ず |
| `joins[].taken` | 真偽 | 必ず |
| `joins[].version` | 文字 (空あり) | 必ず |
| `me` | 文字 (空あり) | 必ず |
| `organization` | 文字 (空あり) | 必ず |
| `url` | 文字 | 必ず |

1 件も無い時: 「ありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `not_found`: 見つかりません。

## 行う

### `joins.approve`

接続の申請を認める。申請した側に出ている番号を、人が入れる。段は `human`。行う前に確かめる。使うパーツ: `join-requests`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `code` | 文字、12 文字まで | 必須 | 入力欄「Nexus の側に出ている番号」 |
| `id` | 文字、100 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `other_organization`: この Cc の組織の owner か admin だけができます。
- `owner_only`: 持ち主本人だけができます。
- `wrong_code`: 確認の番号が違います。申請した側に出ている番号と見比べてください。
- `site_taken`: その拠点の名前は、もう使われています。
- `not_found_or_done`: もう終わっているか、見つかりません。

番号は、申請した Nexus の側にだけ出る。Cc の答えには入らないので、画面は見せない。人が見比べて打つ。

### `joins.deny`

接続の申請を断る。段は `human`。行う前に確かめる。使うパーツ: `join-requests`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、100 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `other_organization`: この Cc の組織の owner か admin だけができます。
- `owner_only`: 持ち主本人だけができます。
- `not_found_or_done`: もう終わっているか、見つかりません。

### `joins.revoke`

認めた拠点の資格を取り消し、接続も切る。段は `human`。行う前に確かめる。使うパーツ: `join-sites`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、100 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `other_organization`: この Cc の組織の owner か admin だけができます。
- `owner_only`: 持ち主本人だけができます。
- `not_found_or_done`: もう終わっているか、見つかりません。
