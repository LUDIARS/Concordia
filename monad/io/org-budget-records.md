# AI の使った記録 (`org-budget-records`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

発言の中身は残していません。

開く所: `/ui#org-budget-records`。Cc の画面でだけ開ける

必須パーツ:

- `budget-ledger`: 呼び出しごとに、いくら使ったかを見ます。
- `budget-refusals`: 上限などで断った呼び出しを見ます。
- `budget-admin-log`: だれが上限を変えたかを見ます。

## 行う

### `budget.ledger`

AI の呼び出しごとの使用の記録。段は `human`。使うパーツ: `budget-ledger`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `limit` | 整数、1 から 200 | 任意 | `50` |
| `offset` | 整数、0 から 1000000000 | 任意 | `{$state.from\|num}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `entries[].at` | 時刻 (ミリ秒) | 必ず |
| `entries[].cache_read_tokens` | 整数 | 必ず |
| `entries[].cache_write_tokens` | 整数 | 必ず |
| `entries[].company_tier` | 文字 | 必ず |
| `entries[].estimated` | 真偽 | 必ず |
| `entries[].id` | 文字 | 必ず |
| `entries[].input_tokens` | 整数 | 必ず |
| `entries[].launch_kind` | `consult` `self` | 必ず |
| `entries[].model` | 文字 | 必ず |
| `entries[].output_tokens` | 整数 | 必ず |
| `entries[].subject_tier` | 文字 | 必ず |
| `entries[].turns` | 整数 | 必ず |
| `entries[].usd` | 数 | 必ず |
| `entries[].vendor` | 文字 | 必ず |
| `total` | 整数 | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `ai_budget_unavailable`: この Cc では、AI の予算を使っていません。

### `budget.refusals`

上限などで断った呼び出しの記録。段は `human`。使うパーツ: `budget-refusals`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `limit` | 整数、1 から 200 | 任意 | `50` |
| `offset` | 整数、0 から 1000000000 | 任意 | `{$state.from\|num}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `refusals[].company_id` | 文字 (空あり) | 必ず |
| `refusals[].count` | 整数 | 必ず |
| `refusals[].first_at` | 時刻 (ミリ秒) | 必ず |
| `refusals[].id` | 整数 | 必ず |
| `refusals[].last_at` | 時刻 (ミリ秒) | 必ず |
| `refusals[].reason` | 文字 | 必ず |
| `refusals[].stage` | `launch` `call` | 必ず |
| `refusals[].tier_key` | 文字 (空あり) | 必ず |
| `total` | 整数 | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `ai_budget_unavailable`: この Cc では、AI の予算を使っていません。

### `budget.log`

予算の画面で行った操作の記録。段は `human`。使うパーツ: `budget-admin-log`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `limit` | 整数、1 から 200 | 任意 | `50` |
| `offset` | 整数、0 から 1000000000 | 任意 | `{$state.from\|num}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `entries[].action` | 文字 | 必ず |
| `entries[].after` | 形の決まらない値 | 必ず |
| `entries[].at` | 時刻 (ミリ秒) | 必ず |
| `entries[].before` | 形の決まらない値 | 必ず |
| `entries[].id` | 整数 | 必ず |
| `entries[].reason` | 文字 | 必ず |
| `entries[].target` | 文字 | 必ず |
| `total` | 整数 | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `ai_budget_unavailable`: この Cc では、AI の予算を使っていません。

## 移る先

`#org-budget`、`#org-budget-companies`、`#org-budget-keys`、`#org-budget-people`、`/org-budget`
