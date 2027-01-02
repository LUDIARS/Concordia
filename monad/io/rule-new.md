# ルールを足す (`rule-new`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc で足せるのは、投稿しないルールだけです。

開く所: `/ui#rule-new`。Cc の画面でだけ開ける

必須パーツ:

- `rule-create`: 新しいルールを作ります。
- `patrol-rule-create`: 話題を選んで投稿するルールを作ります。

## 読む

### `chat-rules.event-kinds`

きっかけに選べる出来事。段は `read`。使うパーツ: `rule-create`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `event_kinds` | 文字の並び | 必ず |

### `subsidiaries.list`

子会社と本社内の窓口の一覧。トークンは、あるかどうかだけ。段は `read`。使うパーツ: `patrol-rule-create`、`rule-create`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `subsidiaries` | 並び | 必ず |
| `subsidiaries[].display_name` | 文字 | 必ず |
| `subsidiaries[].id` | 文字 | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。

### `patrol.sources`

巡回の素材を取る所と、使えるか。段は `read`。使うパーツ: `patrol-rule-create`

**C++ の Cc に、まだ口が無い。** 話題を選んで投稿する巡回は AI を使うので、C++ 版の Cc では動かさないと決めている。 想定する口: `GET /v1/rules/sources`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `sources` | 並び | 必ず |
| `sources[].label` | 文字 | 必ず |
| `sources[].sourceId` | 文字 | 必ず |

## 行う

### `chat-rules.create`

ルールを足す。段は `human`。使うパーツ: `rule-create`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、64 文字まで | 必須 | 入力欄「ID」 |
| `description` | 文字 (空あり)、1000 文字まで | 任意 | 入力欄「説明」 |
| `trigger_type` | `tick` `event` | 必須 | 入力欄「きっかけ」 |
| `tick_sec` | 整数 (空あり)、5 から 86400 | 任意 | 入力欄「間隔 (秒)」 |
| `event_kind` | 文字 (空あり)、100 文字まで | 任意 | 入力欄「どの出来事か」 |
| `instructions` | 文字、4000 文字まで | 必須 | 入力欄「何をするか」 |
| `target` | 文字 (空あり)、100 文字まで | 任意 | 入力欄「投稿先」 |
| `cooldown_sec` | 整数、0 から 86400 | 任意 | 入力欄「次まで空ける時間 (秒)」 |
| `subsidiary_id` | 文字 (空あり)、64 文字まで | 任意 | 入力欄「持ち主の子会社」 |
| `enabled` | 真偽 | 任意 | 入力欄「足したら、すぐ有効にする」 |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `rule.id` | 文字 | 必ず |

断り:

- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `secret_in_content`: 鍵やトークンのような文字が入っているので、保存しませんでした。消してから、もう一度送ってください。
- `rule_review_failed`: ルールの中身が決まりに合わないので、保存していません。
- `invalid_subsidiary`: この子会社は登録されていません。

### `patrol.create`

巡回のルールを足す。段は `human`。使うパーツ: `patrol-rule-create`

**C++ の Cc に、まだ口が無い。** 話題を選んで投稿する巡回は AI を使うので、C++ 版の Cc では動かさないと決めている。 想定する口: `PUT /v1/rules`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、64 文字まで | 必須 | 入力欄「ID」 |
| `description` | 文字 (空あり)、1000 文字まで | 任意 | 入力欄「説明」 |
| `subsidiary_id` | 文字 (空あり)、64 文字まで | 任意 | 入力欄「持ち主の子会社」 |
| `trigger_type` | `tick` `event` | 必須 | 入力欄「きっかけ」 |
| `tick_sec` | 整数 (空あり) | 任意 | 入力欄「間隔 (秒)」 |
| `target` | `chitchat` `報告` `ぼやき` | 必須 | 入力欄「投稿先」 |
| `instructions` | 文字、4000 文字まで | 必須 | 入力欄「文を作る時の方針」 |
| `source_ids` | 文字の並び | 任意 | 入力欄「素材を取る所」 |
| `discord_channel` | 文字 (空あり)、300 文字まで | 任意 | 入力欄「投稿する Discord のチャンネル」 |
| `scope_key` | `hq` `public` | 必須 | 入力欄「見せてよい範囲」 |
| `genres` | 文字、1000 文字まで | 任意 | 入力欄「ジャンル」 |
| `service_codes` | 文字、1000 文字まで | 任意 | 入力欄「サービス (出来事の時)」 |
| `renderer` | `oneshot` `template` | 必須 | 入力欄「文の作り方」 |
| `quiet` | `inherit` `none` `set` | 必須 | 入力欄「新しく投稿しない時間帯」 |
| `quiet_start` | 文字、5 文字まで | 任意 | 入力欄「始まり」 |
| `quiet_end` | 文字、5 文字まで | 任意 | 入力欄「終わり」 |
| `root_limit_per_day` | 整数 (空あり) | 任意 | 入力欄「1 日に投稿する数の上限」 |
| `llm_limit_per_day` | 整数 | 必須 | 入力欄「1 日に AI で文を作る数の上限」 |
| `reaction_threshold` | 整数 | 必須 | 入力欄「何人の反応で、もう 1 回投稿するか」 |
| `later_message_threshold` | 整数 | 必須 | 入力欄「何件の発言が続いたら、もう 1 回投稿するか」 |
| `max_replies` | 整数 | 必須 | 入力欄「1 つの会話で返事をする数の上限」 |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `rule.id` | 文字 | 必ず |

断り:

- `rule_review_failed`: ルールの中身が決まりに合わないので、保存していません。

決まりは入れ子にせず、欄ごとに受ける。genres と service_codes は「,」で区切った文字で受け、口の側で並びにする。quiet は inherit なら持ち主の決まりを継ぎ、none なら時間帯なし、set なら quiet_start と quiet_end を使う。

## 移る先

`#patrol`、`#patrol-defaults`、`#patrol-runs`、`#rule`、`#rule-log`、`#rule-new`、`#rules`
