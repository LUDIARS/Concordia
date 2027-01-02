# つながり (`services`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

つながっている物と、つなぐか直す必要がある物を見ます。

開く所: `/ui#services`、メニューにある

必須パーツ:

- `hub-connections`: つながりを直す物を、先に見つけます。
- `service-states`: どの機械で、どのサービスが止まっているかを見ます。
- `machine-list`: 報告の届いていない機械を見つけます。
- `discord-delivery`: 知らせが Discord に届いているかを確かめます。
- `loop-sources`: 読めていない元のデータと、まだ使っていない物を見つけます。

## 読む

### `services.hub`

Hub の表 (各サービスの用件)段は `read`。使うパーツ: `hub-connections`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `services[].attention` | 並び | 必ず |
| `services[].attention[].id` | 文字 | 必ず |
| `services[].attention[].kind` | `human_judgment` `human_action` `failure` | 必ず |
| `services[].attention[].link` | 文字 (空あり) | 必ず |
| `services[].attention[].since` | ISO 8601 の時刻 | 必ず |
| `services[].attention[].title` | 文字 | 必ず |
| `services[].code` | 文字 | 必ず |
| `services[].display` | `ok` `degraded` `blocked` `unknown` `unreachable` `stale` | 必ず |
| `services[].lastReadAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `services[].metrics` | 並び | 無い時がある |
| `services[].metrics[].key` | 文字 | 無い時がある |
| `services[].metrics[].label` | 文字 | 無い時がある |
| `services[].metrics[].unit` | 文字 | 無い時がある |
| `services[].metrics[].value` | 整数 (空あり) | 無い時がある |
| `services[].name` | 文字 | 必ず |
| `services[].observedAt` | ISO 8601 の時刻 | 無い時がある |
| `services[].reason` | 文字 | 無い時がある |
| `services[].summary` | 文字 | 無い時がある |
| `services[].ui` | 文字 | 無い時がある |
| `services[].version` | 文字 | 無い時がある |

1 件も無い時: 「Hub に登録した物は、全部つながっています。」、「つながっている物はありません。」

### `services.list`

サービスの稼働。段は `read`。使うパーツ: `service-states`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `services[].checkedAt` | 時刻 (ミリ秒) (空あり) | 必ず |
| `services[].code` | 文字 | 必ず |
| `services[].name` | 文字 | 必ず |
| `services[].siteId` | 文字 | 必ず |
| `services[].state` | `up` `down` `unknown` `unmonitored` | 必ず |
| `sites[].connected` | 真偽 | 必ず |
| `sites[].id` | 文字 | 必ず |
| `sites[].name` | 文字 | 必ず |
| `sites[].self` | 真偽 | 必ず |
| `sites[].stale` | 真偽 | 必ず |

1 件も無い時: 「見ている機械はありません。」、「見ているサービスはありません。」

断り:

- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。
- `service_status_unavailable`: サービスの稼働を今は読めません。

### `machines.list`

機械ごとの様子。報告の無い機械は unknown。段は `read`。使うパーツ: `machine-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `machines[].active` | 整数 (空あり) | 必ず |
| `machines[].connected` | 真偽 | 必ず |
| `machines[].ended` | 整数 (空あり) | 必ず |
| `machines[].host` | 文字 | 必ず |
| `machines[].last_report_at` | 時刻 (秒) (空あり) | 必ず |
| `machines[].last_seen_at` | 時刻 (秒) (空あり) | 必ず |
| `machines[].lost` | 整数 (空あり) | 必ず |
| `machines[].name` | 文字 (空あり) | 必ず |
| `machines[].reason` | `report_stale` `never_reported` (空あり) | 必ず |
| `machines[].state` | `reporting` `unknown` | 必ず |

1 件も無い時: 「登録した機械はありません。」

断り:

- `nexus_unavailable`: この Cc は、拠点の Nexus からの報告を受けていません。

### `services.discord`

Discord への配達の状態。段は `read`。使うパーツ: `discord-delivery`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `sessions[].channelId` | 文字 (空あり) | 必ず |
| `sessions[].drops` | 並び | 必ず |
| `sessions[].drops[].count` | 整数 | 必ず |
| `sessions[].drops[].lastAt` | 時刻 (ミリ秒) | 必ず |
| `sessions[].drops[].reason` | 文字 | 必ず |
| `sessions[].label` | 文字 | 必ず |
| `sessions[].lastDeliveredTs` | 時刻 (秒) (空あり) | 必ず |
| `sessions[].likelyReasons` | 文字の並び | 必ず |
| `sessions[].likelyReasons[]` | 文字 | 必ず |
| `sessions[].oldestUndeliveredTs` | 時刻 (秒) (空あり) | 必ず |
| `sessions[].sessionId` | 文字 | 必ず |
| `sessions[].state` | `ok` `pending` `stalled` | 必ず |
| `sessions[].undelivered` | 整数 | 必ず |
| `summary.ok` | 整数 | 必ず |
| `summary.pending` | 整数 | 必ず |
| `summary.stalled` | 整数 | 必ず |

1 件も無い時: 「止まっている配達はありません。」

断り:

- `relay_health_unavailable`: この Cc では、Discord への配達を見ていません。

### `loops.list`

ワークフローのループの一覧。今の段・何周めか・だれの番か。counts は段ごとの件数だけ。段は `read`。使うパーツ: `loop-sources`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `loops[].id` | 文字 | 必ず |
| `loops[].readAt` | 時刻 (ミリ秒) (空あり) | 必ず |
| `loops[].readable` | 真偽 | 必ず |
| `loops[].title` | 文字 | 必ず |
| `loops[].used` | 真偽 | 必ず |
| `paths[].id` | 文字 | 必ず |
| `paths[].readAt` | 時刻 (ミリ秒) (空あり) | 必ず |
| `paths[].readable` | 真偽 | 必ず |
| `paths[].title` | 文字 | 必ず |
| `paths[].used` | 真偽 | 必ず |

1 件も無い時: 「元のデータは全部読めています。」、「全部使っています。」

断り:

- `loops_unavailable`: この Cc では、ループの見える化を動かしていません。
