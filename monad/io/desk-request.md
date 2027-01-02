# 依頼 1 件 (`desk-request`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc では、計画の進み具合は出ません。積み直しには、管理トークンが要ります。

開く所: `/ui#desk-request`

受け取る値 (`#desk-request?名前=値`): `id`

必須パーツ:

- `desk-detail`: 頼んだ作業が止まっていないか、人の番かを見ます。

## 読む

### `desk.get`

依頼 1 件と、そのカード。段は `read`。使うパーツ: `desk-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `cards[].card_kind` | `human_judgment` `human_action` | 必ず |
| `cards[].id` | 文字 | 必ず |
| `cards[].raised_at` | 時刻 (ミリ秒) | 必ず |
| `cards[].state` | `open` `closed` `discarded` | 必ず |
| `cards[].summary` | 文字 | 必ず |
| `gen5Stage.label` | 文字 | 無い時がある |
| `projects` | 並び | 必ず |
| `projects[].code` | 文字 | 必ず |
| `projects[].name` | 文字 | 必ず |
| `request.body` | 文字 | 必ず |
| `request.created_at` | 時刻 (ミリ秒) | 必ず |
| `request.delivery` | 文字 (空あり) | 必ず |
| `request.error` | 文字 (空あり) | 必ず |
| `request.links.discord` | 文字 (空あり) | 無い時がある |
| `request.links.web` | 文字 | 無い時がある |
| `request.origin` | `web` `discord` | 必ず |
| `request.project_code` | 文字 (空あり) | 必ず |
| `request.provider` | `claude` `codex` | 必ず |
| `request.routing_issue` | `project` `launch` `delivery` (空あり) | 必ず |
| `request.session_id` | 文字 (空あり) | 必ず |
| `request.state` | `accepted` `launching` `launch_unknown` `running` `finished` `launch_failed` | 必ず |
| `request.task_reference` | 文字 (空あり) | 必ず |

1 件も無い時: 「カードはありません。」

断り:

- `not_found`: 見つかりません。

## 行う

### `desk.choose-project`

依頼の対象プロジェクトを選ぶ。段は `human`。行う前に確かめる。使うパーツ: `desk-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `project` | 文字、100 文字まで | 必須 | 入力欄「プロジェクト」 |
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `desk_disabled`: 依頼窓口は止まっています。
- `invalid_project`: そのプロジェクトは登録されていません。
- `project_selection_unavailable`: 対象を選ぶ所は、もう過ぎています。

### `desk.retry`

台帳へ積み直す。段は `human`。行う前に確かめる。使うパーツ: `desk-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `desk_disabled`: 依頼窓口は止まっています。
- `launch_retry_unavailable`: いまは積み直せません。
- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

## 移る先

`#card`、`#desk`、`/sessions/{$reads.one.request.session_id}`
