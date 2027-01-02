# ID を隠す鍵 (`org-budget-keys`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc では、会社と人ごとの予算は作らない決まりなので、この画面は動きません。

開く所: `/ui#org-budget-keys`。Cc の画面でだけ開ける

必須パーツ:

- `budget-keys`: 依頼した人の ID を隠す鍵の版を替えます。

## 行う

### `budget.keys`

依頼者の ID を隠す鍵の版の一覧。鍵の値は出ない。段は `human`。使うパーツ: `budget-keys`

**C++ の Cc に、まだ口が無い。** 会社と人ごとの AI の予算は、C++ 版の Cc では作らない決まりである。予算は、組織と Cc 自身の 2 段だけにする。 想定する口: `GET /v1/admin/budgets/hmac-keys`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `keys[].link_count` | 整数 | 必ず |
| `keys[].loaded` | 真偽 | 必ず |
| `keys[].state` | `active` `retiring` `retired` `leaked` (空あり) | 必ず |
| `keys[].version` | 整数 | 必ず |
| `missing_versions` | 整数の並び | 必ず |
| `write_version` | 整数 (空あり) | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。

### `budget.set-key`

鍵の版の状態を変える。段は `human`。行う前に確かめる。使うパーツ: `budget-keys`

**C++ の Cc に、まだ口が無い。** 会社と人ごとの AI の予算は、C++ 版の Cc では作らない決まりである。予算は、組織と Cc 自身の 2 段だけにする。 想定する口: `POST /v1/admin/budgets/hmac-keys`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `version` | 整数 | 必須 | `{version}` |
| `state` | `active` `retiring` `retired` `leaked` | 必須 | `active`、`retiring`、`leaked`、`retired` |
| `reason` | 文字、500 文字まで | 任意 | `{$state.reason}` |
| `force` | 真偽 | 任意 | `true` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `key_version_in_use`: この版のひも付けがまだ残っています。

## 移る先

`#org-budget`、`#org-budget-companies`、`#org-budget-people`、`#org-budget-records`、`/org-budget`
