# 子会社の、巡回の初めの決まり (`patrol-defaults`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc は巡回を動かさないので、決まりを変えられません。

開く所: `/ui#patrol-defaults`。Cc の画面でだけ開ける

受け取る値 (`#patrol-defaults?名前=値`): `id`

必須パーツ:

- `patrol-company-pick`: どの子会社の決まりを見るかを選びます。
- `patrol-company-defaults`: その子会社のルール全部に効く決まりを変えます。

## 読む

### `subsidiaries.list`

子会社と本社内の窓口の一覧。トークンは、あるかどうかだけ。段は `read`。使うパーツ: `patrol-company-pick`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `subsidiaries[].display_name` | 文字 | 必ず |
| `subsidiaries[].id` | 文字 | 必ず |

1 件も無い時: 「子会社は登録されていません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。

### `patrol.defaults`

子会社の、巡回の初めの決まり。段は `read`。使うパーツ: `patrol-company-defaults`

**C++ の Cc に、まだ口が無い。** 話題を選んで投稿する巡回は AI を使うので、C++ 版の Cc では動かさないと決めている。 想定する口: `GET /v1/subsidiaries/:id/patrol-defaults`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、64 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `defaults.discord_channel_id` | 文字 (空あり) | 無い時がある |
| `defaults.paused` | 真偽 | 無い時がある |
| `defaults.persona_hint` | 文字 (空あり) | 無い時がある |
| `defaults.quiet_hours.end` | 文字 | 無い時がある |
| `defaults.quiet_hours.start` | 文字 | 無い時がある |
| `defaults.root_limit_per_day` | 整数 | 無い時がある |
| `defaults.topic_keywords` | 文字の並び | 無い時がある |
| `updated_at` | 時刻 (秒) (空あり) | 必ず |
| `updated_by` | 文字 (空あり) | 必ず |

断り:

- `not_found`: 見つかりません。

## 行う

### `patrol.set-defaults`

子会社の、巡回の初めの決まりを変える。全部を入れ替える。段は `human`。使うパーツ: `patrol-company-defaults`

**C++ の Cc に、まだ口が無い。** 話題を選んで投稿する巡回は AI を使うので、C++ 版の Cc では動かさないと決めている。 想定する口: `PUT /v1/subsidiaries/:id/patrol-defaults`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `paused` | 真偽 | 任意 | 入力欄「この子会社の巡回を全部止める (返事も)」 |
| `quiet` | `none` `set` | 必須 | 入力欄「新しく投稿しない時間帯」 |
| `quiet_start` | 文字、5 文字まで | 任意 | 入力欄「始まり」 |
| `quiet_end` | 文字、5 文字まで | 任意 | 入力欄「終わり」 |
| `root_limit_per_day` | 整数 (空あり) | 任意 | 入力欄「1 日に投稿する数の上限」 |
| `discord_channel_id` | 文字 (空あり)、30 文字まで | 任意 | 入力欄「投稿する Discord のチャンネルの ID」 |
| `persona_hint` | 文字 (空あり)、80 文字まで | 任意 | 入力欄「名前の雰囲気」 |
| `topic_keywords` | 文字、2000 文字まで | 任意 | 入力欄「気にしている言葉」 |
| `id` | 文字、64 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `invalid_defaults`: 決まりの中身が正しくありません。
- `not_found`: 見つかりません。

決まりは入れ子にせず、欄ごとに受ける。topic_keywords は「,」で区切った文字で受ける。

## 移る先

`#patrol`、`#patrol-defaults`、`#patrol-runs`、`#rule-log`、`#rule-new`、`#rules`
