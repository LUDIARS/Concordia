# ワーカー (`worker-tokens`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

各環境に置く Cc が、この管制につなぐためのトークンです。1 台に 1 つ出します。Cernere でログインした組織の管理者だけが出せます。

開く所: `/ui#worker-tokens`。Cc の画面でだけ開ける

必須パーツ:

- `worker-token-list`: どの環境がつながっていて、いつ期限が切れるかを見ます。
- `worker-token-code`: 端末からの頼みを、中身を見てから許します。

## 読む

### `session-runs.workers`

公開の道でつなぐワーカーの一覧 (名前・任せた拠点・トークンを出した人と期限・最後に使った時刻・つながっているか)段は `read`。使うパーツ: `worker-token-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `workers[].connected` | 真偽 | 必ず |
| `workers[].expiresAt` | ISO 8601 の時刻 | 必ず |
| `workers[].issuedAt` | ISO 8601 の時刻 | 必ず |
| `workers[].issuedBy` | 文字 | 必ず |
| `workers[].lastUsedAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `workers[].loopSite` | 文字 (空あり) | 必ず |
| `workers[].previousUntil` | ISO 8601 の時刻 (空あり) | 必ず |
| `workers[].reviews` | 真偽 | 必ず |
| `workers[].service` | 文字 | 必ず |
| `workers[].sites` | 文字の並び | 必ず |
| `workers[].thinking` | 真偽 | 必ず |

1 件も無い時: 「まだありません。」

断り:

- `worker_gate_disabled`: この Cc は、離れた所のワーカーを受けない設定です。
- `loopback_only`: ログインした管理者だけが見られます。

### `federation.sites`

登録してある拠点と、つながっているか。段は `read`。使うパーツ: `worker-token-issue`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `sites` | 並び | 必ず |
| `sites[].site_id` | 文字 | 必ず |
| `sites[].status` | `active` `revoked` | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `federation_unavailable`: この Cc は拠点の接続を受けていません。

### `worker-tokens.request`

端末からのトークンの頼みの中身。段は `read`。使うパーツ: `worker-token-request`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `code` | 文字、20 文字まで | 必須 | `{$props.code}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `action` | `issue` `rotate` `revoke` | 必ず |
| `days` | 整数 | 無い時がある |
| `loopSite` | 文字 | 無い時がある |
| `reviews` | 真偽 | 無い時がある |
| `sites` | 文字の並び | 無い時がある |
| `thinking` | 真偽 | 無い時がある |
| `worker` | 文字 | 必ず |

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `worker_gate_disabled`: この Cc は、離れた所のワーカーを受けない設定です。
- `request_not_found`: その番号か合言葉の頼みはありません。打ち間違いか、期限が過ぎています。

## 行う

### `session-runs.rotate-worker-token`

ワーカーのトークンを入れ替える。前の物は 1 時間だけ残る。段は `human`。行う前に確かめる。使うパーツ: `worker-token-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `days` | 整数、1 から 365 | 必須 | 入力欄「使える日数」 |
| `worker` | 文字、64 文字まで | 必須 | `{service}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `expiresAt` | ISO 8601 の時刻 | 必ず |
| `token` | 文字 | 必ず |
| `worker` | 文字 | 必ず |

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `worker_gate_disabled`: この Cc は、離れた所のワーカーを受けない設定です。
- `invalid_days`: 日数は 1 日から 365 日までです。
- `worker_not_found`: このワーカーに、使えるトークンはありません。

トークンの平文は、この答えに 1 度だけ出る。

### `session-runs.revoke-worker-token`

ワーカーのトークンを取り消す。つながっていれば、すぐ切る。段は `human`。行う前に確かめる。使うパーツ: `worker-token-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `worker` | 文字、64 文字まで | 必須 | `{service}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `worker_gate_disabled`: この Cc は、離れた所のワーカーを受けない設定です。
- `worker_not_found`: このワーカーに、使えるトークンはありません。

### `session-runs.revoke-worker-tokens-issued-by`

ある人が出したワーカーのトークンを全部取り消す。段は `human`。行う前に確かめる。使うパーツ: `worker-token-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `issuedBy` | 文字、200 文字まで | 必須 | `{issuedBy}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `workers` | 文字の並び | 必ず |

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `worker_gate_disabled`: この Cc は、離れた所のワーカーを受けない設定です。
- `invalid_body`: 入れた中身の形が違います。

### `session-runs.issue-worker-token`

ワーカーのトークンを出す。平文はこの答えにだけ出る。段は `human`。行う前に確かめる。使うパーツ: `worker-token-issue`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `worker` | 文字、64 文字まで | 必須 | 入力欄「ワーカーの名前」 |
| `sites` | 文字の並び | 必須 | 入力欄「任せる拠点」 |
| `days` | 整数、1 から 365 | 必須 | 入力欄「使える日数」 |
| `thinking` | 真偽 | 任意 | 入力欄「考える仕事も任せる」 |
| `reviews` | 真偽 | 任意 | 入力欄「審査の頼みも任せる」 |
| `loopSite` | 文字、64 文字まで | 任意 | 入力欄「オートループを任せる拠点」 |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `expiresAt` | ISO 8601 の時刻 | 必ず |
| `token` | 文字 | 必ず |
| `worker` | 文字 | 必ず |

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `worker_gate_disabled`: この Cc は、離れた所のワーカーを受けない設定です。
- `invalid_body`: 入れた中身の形が違います。
- `already_issued`: このワーカーには、使えるトークンがもうあります。入れ替えるか、取り消してから出してください。
- `site_taken`: その拠点の名前は、もう使われています。
- `name_taken`: その名前は、もう使われています。
- `invalid_name`: 名前の書き方が違います。
- `invalid_sites`: 使える拠点を 1 つ以上選んでください。
- `invalid_days`: 日数は 1 日から 365 日までです。
- `invalid_loop_site`: オートループを任せる拠点は、任せる拠点の 1 つにしてください。
- `too_many_workers`: 登録できるワーカーの数を超えています。

トークンの平文は、この答えに 1 度だけ出る。画面は、行った人に見せるだけで、どこにも残さない。

### `worker-tokens.approve-request`

端末からの頼みを許す。トークンは、頼んだ端末だけが受け取る。段は `human`。行う前に確かめる。使うパーツ: `worker-token-request`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `code` | 文字、20 文字まで | 必須 | `{$props.code}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `state` | `approved` `failed` | 必ず |

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `worker_gate_disabled`: この Cc は、離れた所のワーカーを受けない設定です。
- `request_not_found`: その番号か合言葉の頼みはありません。打ち間違いか、期限が過ぎています。

できなかった時も 200 で、state が failed になる。トークンの値は、ここには出ない。頼んだ端末だけが受け取る。

### `worker-tokens.decline-request`

端末からの頼みを断る。段は `human`。使うパーツ: `worker-token-request`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `code` | 文字、20 文字まで | 必須 | `{$props.code}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `cernere_login_required`: 公開ホストで Cernere にログインした人だけができます。
- `worker_gate_disabled`: この Cc は、離れた所のワーカーを受けない設定です。
- `request_not_found`: その番号か合言葉の頼みはありません。打ち間違いか、期限が過ぎています。
