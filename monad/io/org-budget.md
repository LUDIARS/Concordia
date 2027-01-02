# AI の予算 (`org-budget`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

会社の鍵で呼ぶ AI の上限です。組織と Cc 自身の、どちらかが足りなければ止まります。日と月は日本の時刻で区切ります。

開く所: `/ui#org-budget`。Cc の画面でだけ開ける

必須パーツ:

- `budget-switch`: 会社の AI を、全部止めるか動かします。
- `budget-org`: 会社の上限と、使った分を見ます。
- `budget-self`: Cc 自身の上限を見ます。

## 行う

### `budget.switch`

Cc の AI を止めているか。段は `human`。使うパーツ: `budget-switch`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `reason` | 文字 | 必ず |
| `stopped` | 真偽 | 必ず |
| `updated_at` | 時刻 (ミリ秒) (空あり) | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `ai_budget_unavailable`: この Cc では、AI の予算を使っていません。

### `budget.stop`

Cc の AI を止める・動かす。段は `human`。行う前に確かめる。使うパーツ: `budget-switch`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `stopped` | 真偽 | 必須 | `true`、`false` |
| `reason` | 文字、500 文字まで | 任意 | `{$state.reason}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `ai_budget_unavailable`: この Cc では、AI の予算を使っていません。
- `ai_disabled`: この Cc では AI を頼む仕組みを切ってあるので、上限は変えられません。
- `invalid_body`: 入れた中身の形が違います。

### `budget.org`

Cc の AI の予算と使った分 (組織)段は `human`。使うパーツ: `budget-org`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `orgs[].config` | 組 (空あり) | 必ず |
| `orgs[].config.day.turns` | 整数 (空あり) | 無い時がある |
| `orgs[].config.day.usd` | 数 (空あり) | 無い時がある |
| `orgs[].config.month.turns` | 整数 (空あり) | 無い時がある |
| `orgs[].config.month.usd` | 数 (空あり) | 無い時がある |
| `orgs[].config.reserve_usd` | 数 | 無い時がある |
| `orgs[].reserve_ok` | 真偽 | 必ず |
| `orgs[].usage.day.reserved.usd` | 数 | 必ず |
| `orgs[].usage.day.settled.turns` | 整数 | 必ず |
| `orgs[].usage.day.settled.usd` | 数 | 必ず |
| `orgs[].usage.month.reserved.usd` | 数 | 必ず |
| `orgs[].usage.month.settled.turns` | 整数 | 必ず |
| `orgs[].usage.month.settled.usd` | 数 | 必ず |
| `orgs[].vendor` | `anthropic` `openai` | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `ai_budget_unavailable`: この Cc では、AI の予算を使っていません。

### `budget.set-org`

組織の上限を変える。day と month は {usd, turns}。段は `human`。行う前に確かめる。使うパーツ: `budget-org-form`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `vendor` | 文字、20 文字まで | 必須 | `{$props.org.vendor}` |
| `day` | 形の決まらない値 | 必須 | `{"usd":"{$state.dayUsd??$props.none.empty\|num}","turns":"{$state.dayTurns??$props.none.empty\|num}"}` |
| `month` | 形の決まらない値 | 必須 | `{"usd":"{$state.monthUsd??$props.none.empty\|num}","turns":"{$state.monthTurns??$props.none.empty\|num}"}` |
| `reserve_usd` | 数、0 から 1000000 | 必須 | `{$state.reserve\|or:0\|num}` |
| `reason` | 文字、500 文字まで | 任意 | `{$state.reason}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `ai_budget_unavailable`: この Cc では、AI の予算を使っていません。
- `ai_disabled`: この Cc では AI を頼む仕組みを切ってあるので、上限は変えられません。
- `invalid_body`: 入れた中身の形が違います。
- `invalid_config`: 上限が合いません。月の USD は必ず入れ、取り置きは月の USD 以下にしてください。

### `budget.self`

Cc の AI の予算と使った分 (Cc 自身)段は `human`。使うパーツ: `budget-self`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `config.day.turns` | 整数 (空あり) | 無い時がある |
| `config.day.usd` | 数 (空あり) | 無い時がある |
| `config.month.turns` | 整数 (空あり) | 無い時がある |
| `config.month.usd` | 数 (空あり) | 無い時がある |
| `usage.day.reserved.usd` | 数 | 必ず |
| `usage.day.settled.turns` | 整数 | 必ず |
| `usage.day.settled.usd` | 数 | 必ず |
| `usage.month.reserved.usd` | 数 | 必ず |
| `usage.month.settled.turns` | 整数 | 必ず |
| `usage.month.settled.usd` | 数 | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `ai_budget_unavailable`: この Cc では、AI の予算を使っていません。

### `budget.set-self`

Cc 自身の上限を変える。day と month は {usd, turns}。段は `human`。行う前に確かめる。使うパーツ: `budget-self-form`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `day` | 形の決まらない値 | 必須 | `{"usd":"{$state.dayUsd??$props.none.empty\|num}","turns":"{$state.dayTurns??$props.none.empty\|num}"}` |
| `month` | 形の決まらない値 | 必須 | `{"usd":"{$state.monthUsd??$props.none.empty\|num}","turns":"{$state.monthTurns??$props.none.empty\|num}"}` |
| `reason` | 文字、500 文字まで | 任意 | `{$state.reason}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `ai_budget_unavailable`: この Cc では、AI の予算を使っていません。
- `ai_disabled`: この Cc では AI を頼む仕組みを切ってあるので、上限は変えられません。
- `invalid_body`: 入れた中身の形が違います。

## 移る先

`#org-budget-companies`、`#org-budget-keys`、`#org-budget-people`、`#org-budget-records`、`/org-budget`
