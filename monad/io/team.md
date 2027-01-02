# チーム 1 件 (`team`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc では、セッションと使用量は出ません。

開く所: `/ui#team`

受け取る値 (`#team?名前=値`): `id`、`company`

必須パーツ:

- `team-summary`: どのチームを見ているかを確かめます。
- `team-goals`: 目標ごとに、どの工程で止まっているかを見ます。
- `team-sessions`: チームのセッションを見ます。
- `team-cost`: 使用量の移り変わりを見ます。

## 読む

### `teams.list`

チームの一覧。段は `read`。使うパーツ: `team-summary`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `subsidiary_id` | 文字、100 文字まで | 任意 | `{$props.company}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `teams[].id` | 文字 | 必ず |
| `teams[].name` | 文字 | 必ず |
| `teams[].repos` | 文字の並び | 必ず |
| `teams[].slug` | 文字 | 必ず |
| `teams[].suspended` | 真偽 | 必ず |

1 件も無い時: 「チームが見つかりません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。

### `cases.list`

Director の案件と状態。段は `read`。使うパーツ: `team-goals`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `team_id` | 文字、200 文字まで | 任意 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `cases[].case` | 組 | 必ず |
| `cases[].case.goal` | 文字 | 必ず |
| `cases[].case.project` | 文字 | 必ず |
| `cases[].case.title` | 文字 | 必ず |
| `cases[].case.updated_at` | 時刻 (ミリ秒) | 必ず |
| `cases[].steps[].blocked_reason` | `run-missing` `run-failed` `human-decision` `internal-note` `not-recorded` (空あり) | 必ず |
| `cases[].steps[].id` | 文字 | 必ず |
| `cases[].steps[].kind` | `plan` `decompose` `delegate` `implement` `review` `confirm` `complete` | 必ず |
| `cases[].steps[].sequence` | 整数 | 必ず |
| `cases[].steps[].status` | `pending` `active` `blocked` `completed` `cancelled` | 必ず |
| `cases[].steps[].title` | 文字 | 必ず |

1 件も無い時: 「このチームの目標はまだありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `director_unavailable`: この Cc では、案件の記録を使えません。

### `teams.sessions`

チームのセッション。段は `read`。使うパーツ: `team-sessions`

**C++ の Cc に、まだ口が無い。** Cc が起こしたセッションの台帳は C++ 版に無く、この口はいつも空を返す。Nexus から届く走行には、チームの欄がまだ無い。 想定する口: `GET /v1/sessions?team_id=`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `team_id` | 文字 | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `sessions[].branch` | 文字 (空あり) | 必ず |
| `sessions[].current_task` | 文字 (空あり) | 必ず |
| `sessions[].id` | 文字 | 必ず |
| `sessions[].provider` | 文字 | 必ず |
| `sessions[].started_at` | 時刻 (秒) | 必ず |
| `sessions[].status` | `active` `lost` `ended` | 必ず |

1 件も無い時: 「このチームのセッションはまだありません。」

### `teams.cost`

チームの使用量の移り変わり。1 時間ごと、7 日分。段は `read`。使うパーツ: `team-cost`

**C++ の Cc に、まだ口が無い。** C++ 版の Cc にも口はあるが、数える元 (Cc が起こしたセッションの記録) が無いので、いつも断る。 想定する口: `GET /v1/teams/:id/cost`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字 | 必須 | `{$props.id}` |
| `bucket` | 整数 | 任意 | `3600` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `points` | 並び | 必ず |
| `points[].at` | 時刻 (ミリ秒) | 必ず |
| `points[].cost_tokens` | 整数 | 必ず |

1 件も無い時: 「使用量の記録はまだありません。」

断り:

- `not_found`: 見つかりません。

今の TS 版は、時刻を秒の ts で返す。線の図はミリ秒を読むので、作る時は at にミリ秒で返す。

## 移る先

`#team-settings`、`#teams`
