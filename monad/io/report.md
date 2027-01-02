# 日報 1 件 (`report`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版では日報を作らないので、ここは空です。

開く所: `/ui#report`。Cc の画面でだけ開ける

受け取る値 (`#report?名前=値`): `id`

必須パーツ:

- `report-detail`: 要約だけで分からない時に、全文を読みます。

## 読む

### `reports.get`

日報 1 件の全文。段は `read`。使うパーツ: `report-detail`

**C++ の Cc に、まだ口が無い。** セッションごとの日報は、C++ 版では作らないと決まっている。セッションを持つのは各自の Nexus で、Cc には元になる記録が無い。 想定する口: `GET /v1/reports/:session_id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `session_id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `duration_sec` | 整数 | 必ず |
| `event_counts[].count` | 整数 | 必ず |
| `event_counts[].kind` | 文字 | 必ず |
| `generated_at` | 時刻 (秒) | 必ず |
| `outcome` | 文字 (空あり) | 必ず |
| `session_id` | 文字 | 必ず |
| `summary_md` | 文字 | 必ず |

1 件も無い時: 「出来事の記録はありません。」

断り:

- `not_found`: 見つかりません。

Node 版は bullets の中に outcome と events を組で返す。名前の決まらない組は画面で並べられないので、組ではなく 1 件ずつの並びで返す。

## 移る先

`#reports`
