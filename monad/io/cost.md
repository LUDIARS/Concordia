# 使用量 (`cost`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

AI の使用量です。報告の無い拠点は、0 ではなく「不明」と出します。C++ 版では、利用制限の割合・チームごと・ほかのサービスの費用は出ません。

開く所: `/ui#cost`。Cc の画面でだけ開ける

必須パーツ:

- `usage-by-org`: どの拠点がどれだけ使ったかを、今日と 1 週間で見ます。
- `usage-timeline`: 急に増えた時刻を見つけます。
- `usage-limits`: 利用制限に近づいていないかを見ます。

## 読む

### `usage.overview`

今日と直近 7 日の使用量。段は `read`。使うパーツ: `usage-by-org`、`usage-sessions`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `channels[].costTokens` | 整数 (空あり) | 必ず |
| `channels[].provider` | 文字 | 必ず |
| `channels[].sessionId` | 文字 | 必ず |
| `windows` | 組 | 必ず |
| `windows.daily.headOffice.tokens` | 整数 (空あり) | 必ず |
| `windows.daily.label` | 文字 | 必ず |
| `windows.daily.subsidiaries[].id` | 文字 | 必ず |
| `windows.daily.subsidiaries[].name` | 文字 | 必ず |
| `windows.daily.subsidiaries[].state` | `reported` `stale` `tasks_only` `unreported` | 必ず |
| `windows.daily.subsidiaries[].tokens` | 整数 (空あり) | 必ず |
| `windows.daily.totalTokens` | 整数 (空あり) | 必ず |
| `windows.weekly.headOffice.tokens` | 整数 (空あり) | 必ず |
| `windows.weekly.label` | 文字 | 必ず |
| `windows.weekly.subsidiaries[].id` | 文字 | 必ず |
| `windows.weekly.subsidiaries[].name` | 文字 | 必ず |
| `windows.weekly.subsidiaries[].state` | `reported` `stale` `tasks_only` `unreported` | 必ず |
| `windows.weekly.subsidiaries[].tokens` | 整数 (空あり) | 必ず |
| `windows.weekly.totalTokens` | 整数 (空あり) | 必ず |

1 件も無い時: 「拠点はまだありません。」、「動いている走行はありません。」

断り:

- `nexus_usage_unavailable`: この Cc は使用量を集めていません。

### `usage.timeseries`

使用量の時系列。since は始まりの時刻 (秒)、bucket は 1 つの升の長さ (秒)段は `read`。使うパーツ: `usage-timeline`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `bucket` | 整数、1 から 31536000 | 任意 | `{$state.bucket\|num}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `points` | 並び | 必ず |
| `providerPoints` | 並び | 必ず |
| `providerPoints[].provider` | 文字 | 必ず |
| `providerPoints[].sessions` | 整数 | 必ず |
| `providerPoints[].spentTokens` | 整数 | 必ず |
| `providerPoints[].ts` | 時刻 (秒) | 必ず |

1 件も無い時: 「この間の使用量はありません。」

断り:

- `nexus_usage_unavailable`: この Cc は使用量を集めていません。

contextTokens も返るが、C++ 版では集めていないのでいつも 0。見せない。

### `teams.list`

チームの一覧。段は `read`。使うパーツ: `usage-by-team`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `teams` | 並び | 必ず |
| `teams[].id` | 文字 | 必ず |
| `teams[].name` | 文字 | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。

### `usage.by-team`

チームの使用量の時系列。段は `read`。使うパーツ: `team-usage-lines`

**C++ の Cc に、まだ口が無い。** C++ 版の使用量は拠点ごとに集めていて、どのチームの分かをまだ持たない。 想定する口: `GET /v1/teams/:team_id/cost`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `team_id` | 文字、100 文字まで | 必須 | `{$props.team}` |
| `bucket` | 整数 | 任意 | `3600` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `points` | 並び | 必ず |
| `points[].at` | 時刻 (ミリ秒) | 必ず |
| `points[].cost_tokens` | 整数 | 必ず |

1 件も無い時: 「このチームの使用量の記録は、まだありません。」

断り:

- `not_found`: 見つかりません。

Node 版の時刻は秒 (ts)。折れ線はミリ秒か ISO の時刻しか読めないので、ミリ秒の at で返す。

### `usage.limits`

提供元ごとの利用制限の、使った割合の時系列。段は `read`。使うパーツ: `usage-limits`

**C++ の Cc に、まだ口が無い。** 各提供元の制限の割合は各自の PC にしか無く、C++ 版の同じ口は、いつも空を返す。Nexus が割合も報告すれば出せる。 想定する口: `GET /v1/cost/limit-timeseries`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `points` | 並び | 必ず |
| `points[].at` | 時刻 (ミリ秒) | 必ず |
| `points[].plan` | 文字 (空あり) | 必ず |
| `points[].provider` | 文字 | 必ず |
| `points[].used5hPct` | 数 (空あり) | 必ず |
| `points[].usedWeeklyPct` | 数 (空あり) | 必ず |

1 件も無い時: 「まだ記録がありません。」

Node 版の時刻は秒 (ts)。折れ線はミリ秒か ISO の時刻しか読めないので、ミリ秒の at で返す。

### `usage.by-service`

ほかのサービスが送った AI の費用の集計。段は `read`。使うパーツ: `usage-by-service`

**C++ の Cc に、まだ口が無い。** ほかのサービスの費用を Cc に集めるのは、C++ 版ではやめると決まっている。 想定する口: `GET /v1/cost-feed`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `byModel` | 並び | 必ず |
| `byModel[].cacheReadTokens` | 整数 | 必ず |
| `byModel[].calls` | 整数 | 必ず |
| `byModel[].costUsd` | 数 | 必ず |
| `byModel[].key` | 文字 | 必ず |
| `byModel[].sessions` | 整数 | 必ず |
| `byService[].cacheReadTokens` | 整数 | 必ず |
| `byService[].calls` | 整数 | 必ず |
| `byService[].costUsd` | 数 | 必ず |
| `byService[].key` | 文字 | 必ず |
| `byService[].sessions` | 整数 | 必ず |
| `total` | 組 | 必ず |
| `total.calls` | 整数 | 必ず |
| `total.costUsd` | 数 | 必ず |
| `total.sessions` | 整数 | 必ず |

1 件も無い時: 「ほかのサービスからは、まだ届いていません。」
