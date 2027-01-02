# 会社ごとの AI の予算 (`org-budget-companies`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc では、会社と人ごとの予算は作らない決まりなので、この画面は動きません。

開く所: `/ui#org-budget-companies`。Cc の画面でだけ開ける

必須パーツ:

- `budget-companies`: 会社ごとの上限と、同時に動いている数を見ます。

## 行う

### `budget.companies`

会社ごとの AI の上限と使った分。段は `human`。使うパーツ: `budget-companies`

**C++ の Cc に、まだ口が無い。** 会社と人ごとの AI の予算は、C++ 版の Cc では作らない決まりである。予算は、組織と Cc 自身の 2 段だけにする。 想定する口: `GET /v1/admin/budgets/companies`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `companies[].company_id` | 文字 | 必ず |
| `companies[].config.day.turns` | 整数 (空あり) | 無い時がある |
| `companies[].config.day.usd` | 数 (空あり) | 無い時がある |
| `companies[].config.max_new_requesters_per_day` | 整数 (空あり) | 無い時がある |
| `companies[].config.max_sessions` | 整数 (空あり) | 無い時がある |
| `companies[].config.max_sessions_per_person` | 整数 (空あり) | 無い時がある |
| `companies[].config.month.turns` | 整数 (空あり) | 無い時がある |
| `companies[].config.month.usd` | 数 (空あり) | 無い時がある |
| `companies[].config.newcomer_person.day.turns` | 整数 (空あり) | 無い時がある |
| `companies[].config.newcomer_person.day.usd` | 数 (空あり) | 無い時がある |
| `companies[].config.newcomer_person.month.turns` | 整数 (空あり) | 無い時がある |
| `companies[].config.newcomer_person.month.usd` | 数 (空あり) | 無い時がある |
| `companies[].config.session.turns` | 整数 (空あり) | 無い時がある |
| `companies[].config.session.usd` | 数 (空あり) | 無い時がある |
| `companies[].config.verified_person.day.turns` | 整数 (空あり) | 無い時がある |
| `companies[].config.verified_person.day.usd` | 数 (空あり) | 無い時がある |
| `companies[].config.verified_person.month.turns` | 整数 (空あり) | 無い時がある |
| `companies[].config.verified_person.month.usd` | 数 (空あり) | 無い時がある |
| `companies[].head_office` | 真偽 | 必ず |
| `companies[].name` | 文字 | 必ず |
| `companies[].required_missing` | 真偽 | 必ず |
| `companies[].sessions.active` | 整数 | 必ず |
| `companies[].sessions.max` | 整数 (空あり) | 必ず |
| `companies[].sessions.max_per_person` | 整数 (空あり) | 必ず |
| `companies[].sessions.reached` | 真偽 | 必ず |
| `companies[].usage.day.reserved.usd` | 数 | 必ず |
| `companies[].usage.day.settled.turns` | 整数 | 必ず |
| `companies[].usage.day.settled.usd` | 数 | 必ず |
| `companies[].usage.month.reserved.usd` | 数 | 必ず |
| `companies[].usage.month.settled.turns` | 整数 | 必ず |
| `companies[].usage.month.settled.usd` | 数 | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

### `budget.set-company`

会社の上限と、その会社の人の既定を変える。段は `human`。行う前に確かめる。使うパーツ: `budget-company-form`

**C++ の Cc に、まだ口が無い。** 会社と人ごとの AI の予算は、C++ 版の Cc では作らない決まりである。予算は、組織と Cc 自身の 2 段だけにする。 想定する口: `PUT /v1/admin/budgets/companies/:company_id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `company_id` | 文字 | 必須 | `{$props.company.company_id}` |
| `day` | 組 | 必須 | `{"usd":"{$state.dayUsd??$props.none.empty\|num}","turns":"{$state.dayTurns??$props.none.empty\|num}"}` |
| `month` | 組 | 必須 | `{"usd":"{$state.monthUsd??$props.none.empty\|num}","turns":"{$state.monthTurns??$props.none.empty\|num}"}` |
| `session` | 組 | 必須 | `{"usd":"{$state.sessionUsd??$props.none.empty\|num}","turns":"{$state.sessionTurns??$props.none.empty\|num}"}` |
| `verified_person` | 組 | 必須 | `{"day":{"usd":"{$state.knownDayUsd??$props.none.empty\|num}","turns":"{$state.knownDayTurns??$props.none.empty\|num}"},"month":{"usd":"{$state.knownMonthUsd??$props.none.empty\|num}","turns":"{$state.knownMonthTurns??$props.none.empty\|num}"}}` |
| `newcomer_person` | 組 | 必須 | `{"day":{"usd":"{$state.newDayUsd??$props.none.empty\|num}","turns":"{$state.newDayTurns??$props.none.empty\|num}"},"month":{"usd":"{$state.newMonthUsd??$props.none.empty\|num}","turns":"{$state.newMonthTurns??$props.none.empty\|num}"}}` |
| `max_sessions` | 整数 (空あり) | 任意 | `{$state.max??$props.none.empty\|num}` |
| `max_sessions_per_person` | 整数 (空あり) | 任意 | `{$state.perPerson??$props.none.empty\|num}` |
| `max_new_requesters_per_day` | 整数 (空あり) | 任意 | `{$state.newPerDay??$props.none.empty\|num}` |
| `reason` | 文字、500 文字まで | 任意 | `{$state.reason}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `invalid_config`: 上限が合いません。月の USD は必ず入れ、取り置きは月の USD 以下にしてください。

## 移る先

`#org-budget`、`#org-budget-keys`、`#org-budget-people`、`#org-budget-records`、`/org-budget`
