# 稼働の様子 (`monitor`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc では、機械の CPU とメモリは出ません。各自の Nexus の画面で見ます。

開く所: `/ui#monitor`

必須パーツ:

- `busy-projects`: 同じプロジェクトで重なっている走行を見つけます。
- `lost-runs`: 報告が途絶えた走行を見つけます。
- `machine-list`: どの機械で何件動いているかを見ます。
- `discord-delivery`: 知らせが止まっていないかを見ます。

## 読む

### `sessions.list`

動いている・途絶えた・終わった走行。段は `read`。使うパーツ: `busy-projects`、`lost-runs`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `active[].host` | 文字 | 必ず |
| `active[].id` | 文字 | 必ず |
| `active[].last_seen_at` | 時刻 (秒) | 必ず |
| `active[].provider` | 文字 | 必ず |
| `active[].repo_path` | 文字 | 必ず |
| `lost[].host` | 文字 | 必ず |
| `lost[].id` | 文字 | 必ず |
| `lost[].last_seen_at` | 時刻 (秒) | 必ず |
| `lost[].metadata.nexus.environment` | 文字 | 必ず |
| `lost[].metadata.project` | 文字 | 無い時がある |
| `lost[].provider` | 文字 | 必ず |
| `repos[].count` | 整数 | 必ず |
| `repos[].key` | 文字 | 必ず |

1 件も無い時: 「重なっている走行はありません。」、「動いている走行はありません。」、「途絶えた走行はありません。」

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

### `machines.load`

機械 1 台の CPU とメモリ、走行ごとのメモリ、多く使っているプログラム。段は `read`。使うパーツ: `machine-load`

**C++ の Cc に、まだ口が無い。** Cc は個人の機械の中を見ない決まりなので、機械の様子は各自の Nexus の側にある。C++ 版の口は、いつも空を返す。 想定する口: `GET /v1/monitor/metrics`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `snapshot` | 組 (空あり) | 必ず |
| `snapshot.host.cpuCount` | 整数 | 無い時がある |
| `snapshot.host.loadPct` | 整数 (空あり) | 無い時がある |
| `snapshot.host.totalMemText` | 文字 | 無い時がある |
| `snapshot.host.usedMemPct` | 整数 | 無い時がある |
| `snapshot.host.usedMemText` | 文字 | 無い時がある |
| `snapshot.sampled_at` | 時刻 (ミリ秒) | 無い時がある |
| `snapshot.sessions[].label` | 文字 | 無い時がある |
| `snapshot.sessions[].pid` | 整数 | 無い時がある |
| `snapshot.sessions[].procCount` | 整数 | 無い時がある |
| `snapshot.sessions[].rss` | 整数 | 無い時がある |
| `snapshot.sessions[].rssText` | 文字 | 無い時がある |
| `snapshot.sessions[].session_id` | 文字 | 無い時がある |
| `snapshot.sessions[].status` | `active` `lost` `abandoned` `ended` | 無い時がある |
| `snapshot.topProcesses[].count` | 整数 | 無い時がある |
| `snapshot.topProcesses[].name` | 文字 | 無い時がある |
| `snapshot.topProcesses[].rss` | 整数 | 無い時がある |
| `snapshot.topProcesses[].rssText` | 文字 | 無い時がある |

1 件も無い時: 「走行はありません。」、「ありません。」

宣言の画面は単位の計算ができないので、読める形にした文字 (rssText など。「1.2 GiB」) も一緒に返す。

## 移る先

`#run`
