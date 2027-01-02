# 走行 1 件 (`run`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc からは走行を止められません。各自の Nexus で止めます。

開く所: `/ui#run`。Cc の画面でだけ開ける

受け取る値 (`#run?名前=値`): `id`

必須パーツ:

- `run-detail`: どの機械の、どの作業の走行かを確かめます。

## 読む

### `sessions.list`

動いている・途絶えた・終わった走行。段は `read`。使うパーツ: `run-detail`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `active[].host` | 文字 | 必ず |
| `active[].id` | 文字 | 必ず |
| `active[].last_seen_at` | 時刻 (秒) | 必ず |
| `active[].metadata.nexus.environment` | 文字 | 必ず |
| `active[].metadata.nexus.lictor` | 形の決まらない値 | 必ず |
| `active[].metadata.nexus.pr_url` | 文字 (空あり) | 必ず |
| `active[].metadata.nexus.received_at` | ISO 8601 の時刻 | 必ず |
| `active[].metadata.nexus.stale` | 真偽 | 必ず |
| `active[].metadata.nexus.state` | 文字 | 必ず |
| `active[].metadata.nexus.task_keys` | 文字の並び | 必ず |
| `active[].metadata.project` | 文字 | 無い時がある |
| `active[].provider` | 文字 | 必ず |
| `active[].status` | `active` `lost` `ended` | 必ず |
| `lost[].host` | 文字 | 必ず |
| `lost[].id` | 文字 | 必ず |
| `lost[].last_seen_at` | 時刻 (秒) | 必ず |
| `lost[].metadata.nexus.environment` | 文字 | 必ず |
| `lost[].metadata.nexus.lictor` | 形の決まらない値 | 必ず |
| `lost[].metadata.nexus.pr_url` | 文字 (空あり) | 必ず |
| `lost[].metadata.nexus.received_at` | ISO 8601 の時刻 | 必ず |
| `lost[].metadata.nexus.stale` | 真偽 | 必ず |
| `lost[].metadata.nexus.state` | 文字 | 必ず |
| `lost[].metadata.nexus.task_keys` | 文字の並び | 必ず |
| `lost[].metadata.project` | 文字 | 無い時がある |
| `lost[].provider` | 文字 | 必ず |
| `lost[].status` | `active` `lost` `ended` | 必ず |
| `recent_ended[].host` | 文字 | 必ず |
| `recent_ended[].id` | 文字 | 必ず |
| `recent_ended[].last_seen_at` | 時刻 (秒) | 必ず |
| `recent_ended[].metadata.nexus.environment` | 文字 | 必ず |
| `recent_ended[].metadata.nexus.lictor` | 形の決まらない値 | 必ず |
| `recent_ended[].metadata.nexus.pr_url` | 文字 (空あり) | 必ず |
| `recent_ended[].metadata.nexus.received_at` | ISO 8601 の時刻 | 必ず |
| `recent_ended[].metadata.nexus.stale` | 真偽 | 必ず |
| `recent_ended[].metadata.nexus.state` | 文字 | 必ず |
| `recent_ended[].metadata.nexus.task_keys` | 文字の並び | 必ず |
| `recent_ended[].metadata.project` | 文字 | 無い時がある |
| `recent_ended[].provider` | 文字 | 必ず |
| `recent_ended[].status` | `active` `lost` `ended` | 必ず |

1 件も無い時: 「この走行は、もう一覧にありません。」

断り:

- `nexus_unavailable`: この Cc は、拠点の Nexus からの報告を受けていません。

## 行う

### `sessions.stop`

走行 1 つを、すぐに止める。段は `human`。行う前に確かめる。使うパーツ: `run-detail`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、止めもしない決まりなので、各自の Nexus の側にある。 想定する口: `POST /v1/admin/stop-session/:id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。

## 移る先

`#chat`、`#monitor`
