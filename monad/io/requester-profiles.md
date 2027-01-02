# 依頼者メモ (`requester-profiles`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

頼む人に合わせて、答えの細かさを変えるためのメモです。Cc の外へは出しません。

開く所: `/ui#requester-profiles`。Cc の画面でだけ開ける

受け取る値 (`#requester-profiles?名前=値`): `company`

必須パーツ:

- `company-pick`: どの会社の人のメモを見るかを決めます。
- `requester-list`: 人ごとの技術の程度と役職を直します。
- `requester-add`: まだ並んでいない人のメモを作ります。

## 読む

### `subsidiaries.list`

子会社と本社内の窓口の一覧。トークンは、あるかどうかだけ。段は `read`。使うパーツ: `company-pick`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `subsidiaries` | 並び | 必ず |
| `subsidiaries[].display_name` | 文字 | 必ず |
| `subsidiaries[].id` | 文字 | 必ず |
| `subsidiaries[].name` | 文字 | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。

### `requesters.list`

会社ごとの依頼者メモの一覧。段は `read`。使うパーツ: `requester-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `subsidiary_id` | 文字、120 文字まで | 任意 | `{$props.company}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `profiles[].activities` | 文字 | 必ず |
| `profiles[].display_name` | 文字 | 必ず |
| `profiles[].id` | 文字 | 必ず |
| `profiles[].notes` | 文字 | 必ず |
| `profiles[].platform` | `discord` `slack` | 必ず |
| `profiles[].platform_user_id` | 文字 | 必ず |
| `profiles[].role_title` | 文字 | 必ず |
| `profiles[].skill_level` | 文字 | 必ず |
| `profiles[].subsidiary_id` | 文字 (空あり) | 必ず |
| `profiles[].updated_at` | 時刻 (ミリ秒) | 必ず |

1 件も無い時: 「当たる依頼者メモはありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。

## 行う

### `requesters.save`

依頼者メモを足す・書き直す。段は `human`。使うパーツ: `requester-add`、`requester-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `display_name` | 文字、100 文字まで | 任意 | 入力欄「表示名」 |
| `skill_level` | 文字、200 文字まで | 任意 | 入力欄「技術の程度」 |
| `role_title` | 文字、200 文字まで | 任意 | 入力欄「役職」 |
| `activities` | 文字、4000 文字まで | 任意 | 入力欄「やっていること」 |
| `notes` | 文字、8000 文字まで | 任意 | 入力欄「前もって知っておいてほしい事」 |
| `subsidiary_id` | 文字 (空あり)、120 文字まで | 任意 | `{subsidiary_id}`、`{$props.company??$props.none.skip}` |
| `platform` | `discord` `slack` | 必須 | `{platform}`、入力欄「入口」 |
| `platform_user_id` | 文字、64 文字まで | 必須 | `{platform_user_id}`、入力欄「ユーザー ID」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `invalid_profile`: 依頼者メモの形が違います。ユーザー ID を確かめてください。

### `requesters.remove`

依頼者メモを消す。段は `human`。行う前に確かめる。使うパーツ: `requester-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `profile_not_found`: この依頼者メモはもうありません。

## 移る先

`#requester-profiles`、`/requester-profiles`
