# 未回答 (`inbox`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc は、質問や工程の記録を持たないので、ここはまだ動きません。待っている判断は、判断カードで答えます。

開く所: `/ui#inbox`

必須パーツ:

- `inbox-list`: 答えを待っている物を、古い順に見ます。

## 読む

### `inbox.list`

人の答えを待っている物の一覧 (質問、判断待ち、止まった工程、承認待ち)段は `read`。使うパーツ: `inbox-list`

**C++ の Cc に、まだ口が無い。** C++ 版の /v1/inbox は、いつも 0 件を返す。質問や工程の記録を Cc が持っていないためで、判断は判断カードに集めている。 想定する口: `GET /v1/inbox`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `items[].key` | 文字 | 必ず |
| `items[].kind` | `design-plan-approval` `ask-card` `inquiry-ask-human` `director-blocked` `confirm-pending` | 必ず |
| `items[].pr_number` | 整数 (空あり) | 必ず |
| `items[].raised_at` | 時刻 (ミリ秒) | 必ず |
| `items[].read_at` | 時刻 (ミリ秒) (空あり) | 必ず |
| `items[].repo_origin` | 文字 (空あり) | 必ず |
| `items[].session_id` | 文字 (空あり) | 必ず |
| `items[].snoozed` | 真偽 | 必ず |
| `items[].snoozed_until` | 時刻 (ミリ秒) (空あり) | 必ず |
| `items[].summary` | 文字 | 必ず |

1 件も無い時: 「未回答はありません。」

既読と後回しは、今の画面ではブラウザごとに持つ。C++ 版では、ログインした人ごとに持つ形にする。

## 行う

### `inbox.read`

未回答の 1 件に、自分が見た印を付ける、外す。段は `write`。使うパーツ: `inbox-list`

**C++ の Cc に、まだ口が無い。** C++ 版の口は、印を覚える所が無いので、いつも断る。 想定する口: `POST /v1/inbox/:key/read`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `key` | 文字、500 文字まで | 必須 | `{key}` |
| `read` | 真偽 | 必須 | `true`、`false` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。

### `inbox.snooze`

未回答の 1 件を、決めた時刻まで隠す。時刻を null にすると、すぐ戻す。段は `write`。使うパーツ: `inbox-list`

**C++ の Cc に、まだ口が無い。** C++ 版の口は、時刻を覚える所が無いので、いつも断る。 想定する口: `POST /v1/inbox/:key/snooze`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `key` | 文字、500 文字まで | 必須 | `{key}` |
| `until` | 文字 (空あり) | 必須 | `null`、入力欄「いつまで隠すか」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。

until は ISO 8601 の文字で受ける。

## 移る先

`#cards`、`/prs`、`/sessions/{session_id}`
