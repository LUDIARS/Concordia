# 人ごとの AI の予算 (`org-budget-people`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc では、会社と人ごとの予算は作らない決まりなので、この画面は動きません。

開く所: `/ui#org-budget-people`。Cc の画面でだけ開ける

必須パーツ:

- `budget-find-person`: 本人に残りを聞かれた時に、その人の行を探します。
- `budget-people`: 人ごとの上限を直し、確認した人に印を付けます。

## 行う

### `budget.find-person`

Discord か Slack の ID で依頼者を探す。ID はどこにも残さない。段は `human`。使うパーツ: `budget-find-person`

**C++ の Cc に、まだ口が無い。** 会社と人ごとの AI の予算は、C++ 版の Cc では作らない決まりである。予算は、組織と Cc 自身の 2 段だけにする。 想定する口: `POST /v1/admin/budgets/people/lookup`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `platform` | `discord` `slack` | 必須 | 入力欄「入口」 |
| `requester_id` | 文字、64 文字まで | 必須 | 入力欄「ID」 |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `missing_versions` | 整数の並び | 必ず |
| `people` | 並び | 必ず |
| `people[].display_name` | 文字 | 必ず |
| `people[].id` | 文字 | 必ず |
| `people[].last_used_at` | 時刻 (ミリ秒) (空あり) | 必ず |
| `people[].limits.day.turns` | 整数 (空あり) | 無い時がある |
| `people[].limits.day.usd` | 数 (空あり) | 無い時がある |
| `people[].limits.month.turns` | 整数 (空あり) | 無い時がある |
| `people[].limits.month.usd` | 数 (空あり) | 無い時がある |
| `people[].limits.session.turns` | 整数 (空あり) | 無い時がある |
| `people[].limits.session.usd` | 数 (空あり) | 無い時がある |
| `people[].link_count` | 整数 | 必ず |
| `people[].override` | 組 (空あり) | 必ず |
| `people[].override.day.turns` | 整数 (空あり) | 無い時がある |
| `people[].override.day.usd` | 数 (空あり) | 無い時がある |
| `people[].override.month.turns` | 整数 (空あり) | 無い時がある |
| `people[].override.month.usd` | 数 (空あり) | 無い時がある |
| `people[].override.session.turns` | 整数 (空あり) | 無い時がある |
| `people[].override.session.usd` | 数 (空あり) | 無い時がある |
| `people[].tell` | 文字 | 必ず |
| `people[].usage.day.reserved.usd` | 数 | 必ず |
| `people[].usage.day.settled.turns` | 整数 | 必ず |
| `people[].usage.day.settled.usd` | 数 | 必ず |
| `people[].usage.month.reserved.usd` | 数 | 必ず |
| `people[].usage.month.settled.turns` | 整数 | 必ず |
| `people[].usage.month.settled.usd` | 数 | 必ず |
| `people[].verified` | 真偽 | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

### `budget.set-person`

依頼者の上書きの上限・確認済みの印・表示名を変える。override は {day, month, session} か空で、中はどれも {usd, turns}。段は `human`。行う前に確かめる。使うパーツ: `budget-person`、`budget-person-form`

**C++ の Cc に、まだ口が無い。** 会社と人ごとの AI の予算は、C++ 版の Cc では作らない決まりである。予算は、組織と Cc 自身の 2 段だけにする。 想定する口: `PUT /v1/admin/budgets/people/:id/limits`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字 | 必須 | `{$props.person.id}` |
| `verified` | 真偽 | 任意 | `true`、`false` |
| `reason` | 文字、500 文字まで | 任意 | `確認済みにした`、`新しい依頼者に戻した`、`{$state.reason}` |
| `display_name` | 文字、100 文字まで | 任意 | 入力欄「表示名」 |
| `override` | 形の決まらない値 | 任意 | `{"day":{"usd":"{$state.dayUsd??$props.none.empty\|num}","turns":"{$state.dayTurns??$props.none.empty\|num}"},"month":{"usd":"{$state.monthUsd??$props.none.empty\|num}","turns":"{$state.monthTurns??$props.none.empty\|num}"},"session":{"usd":"{$state.sessionUsd??$props.none.empty\|num}","turns":"{$state.sessionTurns??$props.none.empty\|num}"}}`、`{$props.none.empty}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `person_not_found`: その人の行は見つかりません。

### `budget.person-links`

依頼者にひも付いた入口と鍵の版。ID は出ない。段は `human`。使うパーツ: `budget-person`

**C++ の Cc に、まだ口が無い。** 会社と人ごとの AI の予算は、C++ 版の Cc では作らない決まりである。予算は、組織と Cc 自身の 2 段だけにする。 想定する口: `GET /v1/admin/budgets/people/:id/links`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字 | 必須 | `{$props.person.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `links[].created_at` | 時刻 (ミリ秒) | 必ず |
| `links[].id` | 文字 | 必ず |
| `links[].key_version` | 整数 | 必ず |
| `links[].platform` | `discord` `slack` | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `person_not_found`: その人の行は見つかりません。

### `budget.split-link`

ひも付けを 1 つ、新しい行へ分ける。段は `human`。行う前に確かめる。使うパーツ: `budget-person`

**C++ の Cc に、まだ口が無い。** 会社と人ごとの AI の予算は、C++ 版の Cc では作らない決まりである。予算は、組織と Cc 自身の 2 段だけにする。 想定する口: `POST /v1/admin/budgets/people/:id/links/:link_id/split`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字 | 必須 | `{$props.person.id}` |
| `link_id` | 文字 | 必須 | `{id}` |
| `reason` | 文字、500 文字まで | 任意 | `ひも付けを分けた` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `person_not_found`: その人の行は見つかりません。

### `budget.people`

依頼者ごとの AI の上限と使った分。段は `human`。使うパーツ: `budget-people`

**C++ の Cc に、まだ口が無い。** 会社と人ごとの AI の予算は、C++ 版の Cc では作らない決まりである。予算は、組織と Cc 自身の 2 段だけにする。 想定する口: `GET /v1/admin/budgets/people`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `company_id` | 文字 | 任意 | `{$state.company??$props.none.skip}` |
| `limit` | 整数 | 任意 | `50` |
| `offset` | 整数 | 任意 | `{$state.from\|num}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `people` | 並び | 必ず |
| `people[].company_name` | 文字 | 必ず |
| `people[].display_name` | 文字 | 必ず |
| `people[].id` | 文字 | 必ず |
| `people[].last_used_at` | 時刻 (ミリ秒) (空あり) | 必ず |
| `people[].limits.day.turns` | 整数 (空あり) | 無い時がある |
| `people[].limits.day.usd` | 数 (空あり) | 無い時がある |
| `people[].limits.month.turns` | 整数 (空あり) | 無い時がある |
| `people[].limits.month.usd` | 数 (空あり) | 無い時がある |
| `people[].limits.session.turns` | 整数 (空あり) | 無い時がある |
| `people[].limits.session.usd` | 数 (空あり) | 無い時がある |
| `people[].link_count` | 整数 | 必ず |
| `people[].override` | 組 (空あり) | 必ず |
| `people[].override.day.turns` | 整数 (空あり) | 無い時がある |
| `people[].override.day.usd` | 数 (空あり) | 無い時がある |
| `people[].override.month.turns` | 整数 (空あり) | 無い時がある |
| `people[].override.month.usd` | 数 (空あり) | 無い時がある |
| `people[].override.session.turns` | 整数 (空あり) | 無い時がある |
| `people[].override.session.usd` | 数 (空あり) | 無い時がある |
| `people[].tell` | 文字 | 必ず |
| `people[].usage.day.reserved.usd` | 数 | 必ず |
| `people[].usage.day.settled.turns` | 整数 | 必ず |
| `people[].usage.day.settled.usd` | 数 | 必ず |
| `people[].usage.month.reserved.usd` | 数 | 必ず |
| `people[].usage.month.settled.turns` | 整数 | 必ず |
| `people[].usage.month.settled.usd` | 数 | 必ず |
| `people[].verified` | 真偽 | 必ず |
| `total` | 整数 | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

tell は、本人へ伝える文 (割合だけで、金額は入れない)。今は画面が計算しているが、宣言は計算を書けないので、口が返す。

### `budget.merge-people`

同じ人の 2 つの行を 1 つにまとめる。段は `human`。行う前に確かめる。使うパーツ: `budget-people`

**C++ の Cc に、まだ口が無い。** 会社と人ごとの AI の予算は、C++ 版の Cc では作らない決まりである。予算は、組織と Cc 自身の 2 段だけにする。 想定する口: `POST /v1/admin/budgets/people/merge`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `from` | 文字 | 必須 | 入力欄「まとめる元」 |
| `into` | 文字 | 必須 | 入力欄「まとめる先」 |
| `reason` | 文字、500 文字まで | 任意 | 入力欄「理由」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `person_not_found`: その人の行は見つかりません。

## 移る先

`#org-budget`、`#org-budget-companies`、`#org-budget-keys`、`#org-budget-records`、`/org-budget`
