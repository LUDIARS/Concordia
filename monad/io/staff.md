# 社員名簿 (`staff`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

役職で、できる事が決まります。名簿に無い人は、ヒラ社員と同じ扱いです。

開く所: `/ui#staff`

必須パーツ:

- `staff-warnings`: 権限のある人がいなくて止まる事を防ぎます。
- `staff-list`: だれがどの役職かを見て、変えます。
- `staff-add`: まだ話していない人に、先に役職を付けます。
- `staff-roles`: 役職で何ができるかを確かめます。

## 読む

### `teams.staff`

社員名簿。段は `read`。使うパーツ: `staff-list`、`staff-roles`、`staff-warnings`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `capabilities[].capability` | 文字 | 必ず |
| `capabilities[].label` | 文字 | 必ず |
| `capabilities[].min_role_label` | 文字 | 必ず |
| `counts` | 組 | 必ず |
| `counts.discord.executive` | 整数 | 必ず |
| `counts.discord.manager` | 整数 | 必ず |
| `counts.discord.staff` | 整数 | 必ず |
| `counts.slack.executive` | 整数 | 必ず |
| `counts.slack.manager` | 整数 | 必ず |
| `counts.slack.staff` | 整数 | 必ず |
| `has_executive` | 真偽 | 必ず |
| `members[].display_name` | 文字 | 必ず |
| `members[].last_seen_at` | 時刻 (ミリ秒) | 必ず |
| `members[].note` | 文字 | 必ず |
| `members[].platform` | `discord` `slack` | 必ず |
| `members[].platform_user_id` | 文字 | 必ず |
| `members[].profile_name` | 文字 | 必ず |
| `members[].role` | `staff` `manager` `executive` | 必ず |
| `roles[].capabilities[].capability` | 文字 | 必ず |
| `roles[].capabilities[].label` | 文字 | 必ず |
| `roles[].label` | 文字 | 必ず |
| `roles[].role` | 文字 | 必ず |

1 件も無い時: 「当たる人はいません。役職を付けて足した人だけが載ります。」

断り:

- `staff_unavailable`: この Cc では、社員名簿を読めません。

## 行う

### `staff.update`

社員の役職かメモを変える。段は `human`。行う前に確かめる。使うパーツ: `staff-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `role` | `staff` `manager` `executive` | 任意 | 入力欄「役職」 |
| `platform` | 文字、20 文字まで | 必須 | `{platform}` |
| `platform_user_id` | 文字、64 文字まで | 必須 | `{platform_user_id}` |
| `note` | 文字、2000 文字まで | 任意 | 入力欄「メモ」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `invalid_body`: 入れた中身の形が違います。
- `not_found`: 見つかりません。

### `staff.remove`

社員名簿から外す。段は `human`。行う前に確かめる。使うパーツ: `staff-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `platform` | 文字、20 文字まで | 必須 | `{platform}` |
| `platform_user_id` | 文字、64 文字まで | 必須 | `{platform_user_id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

### `staff.add`

社員名簿へ人を足す。段は `human`。行う前に確かめる。使うパーツ: `staff-add`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `platform` | `discord` `slack` | 必須 | 入力欄「入口」 |
| `platform_user_id` | 文字、64 文字まで | 必須 | 入力欄「ユーザー ID」 |
| `display_name` | 文字、200 文字まで | 任意 | 入力欄「名前」 |
| `role` | `staff` `manager` `executive` | 必須 | 入力欄「役職」 |
| `note` | 文字、2000 文字まで | 任意 | 入力欄「メモ」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `invalid_body`: 入れた中身の形が違います。
- `invalid_user_id`: ユーザー ID の形が違います。

## 移る先

`/staff`
