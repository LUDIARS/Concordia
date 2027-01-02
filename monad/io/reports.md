# 日報 (`reports`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

セッションが終わるたびに AI が書く日報です。C++ 版では作らないので、ここは空です。

開く所: `/ui#reports`。Cc の画面でだけ開ける

必須パーツ:

- `report-list`: 終わったセッションが何をしたかを、後から読み返します。

## 読む

### `reports.list`

セッションごとの日報の一覧 (新しい順)段は `read`。使うパーツ: `report-list`

**C++ の Cc に、まだ口が無い。** セッションごとの日報は、C++ 版では作らないと決まっている。セッションを持つのは各自の Nexus で、Cc には元になる記録が無い。 想定する口: `GET /v1/reports`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `limit` | 整数 | 任意 | `50` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `reports[].duration_sec` | 整数 | 必ず |
| `reports[].generated_at` | 時刻 (秒) | 必ず |
| `reports[].outcome` | 文字 (空あり) | 必ず |
| `reports[].session_id` | 文字 | 必ず |
| `reports[].summary_preview` | 文字 | 必ず |

1 件も無い時: 「まだ日報がありません。」

Node 版は bullets の中に outcome と events を組で返す。名前の決まらない組は画面で並べられないので、組ではなく 1 件ずつの並びで返す。

## 行う

### `reports.remove`

日報を 1 件消す。段は `human`。行う前に確かめる。使うパーツ: `report-list`

**C++ の Cc に、まだ口が無い。** セッションごとの日報は、C++ 版では作らないと決まっている。セッションを持つのは各自の Nexus で、Cc には元になる記録が無い。 想定する口: `DELETE /v1/reports/:session_id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{session_id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。

## 移る先

`#report`
