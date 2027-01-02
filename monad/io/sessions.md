# セッション (`sessions`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

AI の走行です。15 分より長く報告が無い物は「途絶えた」に入ります。

開く所: `/ui#sessions`、メニューにある

必須パーツ:

- `session-list`: 途絶えた走行を先に見つけます。

## 読む

### `sessions.list`

動いている・途絶えた・終わった走行。段は `read`。使うパーツ: `session-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `active` | 並び | 必ず |
| `active[].group` | 形の決まらない値 | 無い時がある |
| `active[].host` | 文字 | 必ず |
| `active[].id` | 文字 | 必ず |
| `active[].last_seen_at` | 時刻 (秒) | 必ず |
| `active[].metadata.project` | 文字 | 無い時がある |
| `active[].provider` | 文字 | 必ず |
| `active[].size` | 形の決まらない値 | 無い時がある |
| `active[].status` | `active` `lost` `ended` | 必ず |
| `lost` | 並び | 必ず |
| `lost[].group` | 形の決まらない値 | 無い時がある |
| `lost[].host` | 文字 | 必ず |
| `lost[].id` | 文字 | 必ず |
| `lost[].last_seen_at` | 時刻 (秒) | 必ず |
| `lost[].metadata.project` | 文字 | 無い時がある |
| `lost[].provider` | 文字 | 必ず |
| `lost[].size` | 形の決まらない値 | 無い時がある |
| `lost[].status` | `active` `lost` `ended` | 必ず |
| `recent_ended` | 並び | 必ず |
| `recent_ended[].group` | 形の決まらない値 | 無い時がある |
| `recent_ended[].host` | 文字 | 必ず |
| `recent_ended[].id` | 文字 | 必ず |
| `recent_ended[].last_seen_at` | 時刻 (秒) | 必ず |
| `recent_ended[].metadata.project` | 文字 | 無い時がある |
| `recent_ended[].provider` | 文字 | 必ず |
| `recent_ended[].size` | 形の決まらない値 | 無い時がある |
| `recent_ended[].status` | `active` `lost` `ended` | 必ず |

1 件も無い時: 「当たるセッションはありません。」

断り:

- `nexus_unavailable`: この Cc は、拠点の Nexus からの報告を受けていません。

## 移る先

`#run`
