# ルール 1 件 (`rule`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#rule`。Cc の画面でだけ開ける

受け取る値 (`#rule?名前=値`): `id`

必須パーツ:

- `rule-detail`: 直す前に、今の中身を全部読みます。
- `rule-edit`: 間隔や、する事を直します。
- `rule-versions`: 直して困った時に、前の版に戻します。

## 読む

### `chat-rules.list`

間隔か出来事で動くルールの一覧。段は `read`。使うパーツ: `patrol-rule-edit`、`rule-detail`、`rule-edit`、`rule-versions`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `rules[].action_config.discord_channel_id` | 文字 (空あり) | 無い時がある |
| `rules[].action_config.filters.genres` | 文字の並び | 無い時がある |
| `rules[].action_config.filters.service_codes` | 文字の並び | 無い時がある |
| `rules[].action_config.followup.later_message_threshold` | 整数 | 無い時がある |
| `rules[].action_config.followup.max_replies` | 整数 | 無い時がある |
| `rules[].action_config.followup.reaction_threshold` | 整数 | 無い時がある |
| `rules[].action_config.llm_limit_per_day` | 整数 | 無い時がある |
| `rules[].action_config.quiet_hours.end` | 文字 | 無い時がある |
| `rules[].action_config.quiet_hours.start` | 文字 | 無い時がある |
| `rules[].action_config.renderer` | `oneshot` `template` | 無い時がある |
| `rules[].action_config.root_limit_per_day` | 整数 | 無い時がある |
| `rules[].action_config.scope_key` | `hq` `public` | 無い時がある |
| `rules[].action_config.source_ids` | 文字の並び | 無い時がある |
| `rules[].added_at` | 時刻 (秒) | 必ず |
| `rules[].added_by` | 文字 | 必ず |
| `rules[].cooldown_sec` | 整数 | 必ず |
| `rules[].description` | 文字 (空あり) | 必ず |
| `rules[].enabled` | 真偽 | 必ず |
| `rules[].event_kind` | 文字 (空あり) | 必ず |
| `rules[].execution_mode` | `legacy-observe` `patrol` | 必ず |
| `rules[].id` | 文字 | 必ず |
| `rules[].instructions` | 文字 | 必ず |
| `rules[].last_posted_at` | 時刻 (秒) (空あり) | 必ず |
| `rules[].next_due_at` | 時刻 (秒) (空あり) | 必ず |
| `rules[].removed_at` | 時刻 (秒) (空あり) | 必ず |
| `rules[].removed_reason` | 文字 (空あり) | 必ず |
| `rules[].revision` | 整数 | 必ず |
| `rules[].subsidiary_id` | 文字 (空あり) | 必ず |
| `rules[].target` | 文字 (空あり) | 必ず |
| `rules[].tick_sec` | 整数 (空あり) | 必ず |
| `rules[].trigger_type` | `tick` `event` | 必ず |

1 件も無い時: 「このルールはありません。」、「ここで直せるのは、投稿しないルールだけです。」、「このルールは直せません。」

断り:

- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

### `chat-rules.event-kinds`

きっかけに選べる出来事。段は `read`。使うパーツ: `rule-edit`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `event_kinds` | 文字の並び | 必ず |

### `subsidiaries.list`

子会社と本社内の窓口の一覧。トークンは、あるかどうかだけ。段は `read`。使うパーツ: `patrol-rule-edit`、`rule-edit`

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

巡回の素材を取る所と、使えるか。段は `read`。使うパーツ: `patrol-rule-edit`

**C++ の Cc に、まだ口が無い。** 話題を選んで投稿する巡回は AI を使うので、C++ 版の Cc では動かさないと決めている。 想定する口: `GET /v1/rules/sources`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `sources` | 並び | 必ず |
| `sources[].label` | 文字 | 必ず |
| `sources[].sourceId` | 文字 | 必ず |

### `chat-rules.versions`

ルール 1 件の版。段は `read`。使うパーツ: `rule-versions`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、64 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `versions[].actor` | 文字 | 必ず |
| `versions[].created_at` | 時刻 (秒) | 必ず |
| `versions[].note` | 文字 (空あり) | 必ず |
| `versions[].revision` | 整数 | 必ず |
| `versions[].snapshot.instructions` | 文字 | 必ず |

1 件も無い時: 「版はまだありません。」

## 行う

### `chat-rules.toggle`

ルールの入と切を入れ替える。段は `human`。行う前に確かめる。使うパーツ: `rule-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、64 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `secret_in_content`: 鍵やトークンのような文字が入っているので、保存しませんでした。消してから、もう一度送ってください。
- `rule_review_failed`: ルールの中身が決まりに合わないので、保存していません。
- `patrol_unavailable`: C++ 版の Cc は、巡回のルールを動かせません。
- `not_found`: 見つかりません。

### `chat-rules.remove`

ルールを外す。段は `human`。行う前に確かめる。使うパーツ: `rule-detail`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `reason` | 文字、2000 文字まで | 任意 | 入力欄「外す訳」 |
| `id` | 文字、64 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `secret_in_content`: 鍵やトークンのような文字が入っているので、保存しませんでした。消してから、もう一度送ってください。
- `not_found`: 見つかりません。

### `chat-rules.edit`

ルールを直す。新しい版になる。段は `human`。行う前に確かめる。使うパーツ: `rule-edit`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `description` | 文字 (空あり)、1000 文字まで | 任意 | 入力欄「説明」 |
| `trigger_type` | `tick` `event` | 任意 | 入力欄「きっかけ」 |
| `tick_sec` | 整数 (空あり)、5 から 86400 | 任意 | 入力欄「間隔 (秒)」 |
| `event_kind` | 文字 (空あり)、100 文字まで | 任意 | 入力欄「どの出来事か」 |
| `instructions` | 文字、4000 文字まで | 任意 | 入力欄「何をするか」 |
| `target` | 文字 (空あり)、100 文字まで | 任意 | 入力欄「投稿先」 |
| `cooldown_sec` | 整数、0 から 86400 | 任意 | 入力欄「次まで空ける時間 (秒)」 |
| `subsidiary_id` | 文字 (空あり)、64 文字まで | 任意 | 入力欄「持ち主の子会社」 |
| `id` | 文字、64 文字まで | 必須 | `{id}` |
| `expected_revision` | 整数、1 から 1000000000 | 任意 | `{revision}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `secret_in_content`: 鍵やトークンのような文字が入っているので、保存しませんでした。消してから、もう一度送ってください。
- `rule_review_failed`: ルールの中身が決まりに合わないので、保存していません。
- `revision_conflict`: 開いた後に、別の所で直されています。最新の文を読み直してから、もう一度直してください。
- `invalid_subsidiary`: この子会社は登録されていません。
- `not_found`: 見つかりません。

### `patrol.edit`

巡回のルールを直す。新しい版になる。段は `human`。行う前に確かめる。使うパーツ: `patrol-rule-edit`

**C++ の Cc に、まだ口が無い。** 話題を選んで投稿する巡回は AI を使うので、C++ 版の Cc では動かさないと決めている。 想定する口: `PATCH /v1/rules/:id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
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
| `id` | 文字、64 文字まで | 必須 | `{id}` |
| `expected_revision` | 整数 | 必須 | `{revision}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `rule_review_failed`: ルールの中身が決まりに合わないので、保存していません。
- `revision_conflict`: 開いた後に、別の所で直されています。最新の文を読み直してから、もう一度直してください。
- `not_found`: 見つかりません。

決まりは入れ子にせず、欄ごとに受ける。genres と service_codes は「,」で区切った文字で受け、口の側で並びにする。quiet は inherit なら持ち主の決まりを継ぎ、none なら時間帯なし、set なら quiet_start と quiet_end を使う。

### `patrol.preview`

巡回のルールを、投稿せずに試す。段は `human`。使うパーツ: `patrol-try`

**C++ の Cc に、まだ口が無い。** 話題を選んで投稿する巡回は AI を使うので、C++ 版の Cc では動かさないと決めている。 想定する口: `POST /v1/rules/preview`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `rule_id` | 文字、64 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `preview.candidateCount` | 整数 | 必ず |
| `preview.ok` | 真偽 | 必ず |
| `preview.picked.excerpt` | 文字 | 無い時がある |
| `preview.picked.title` | 文字 | 無い時がある |
| `preview.picked.url` | 文字 | 無い時がある |
| `preview.reason` | 文字 | 必ず |
| `preview.sourceErrors[].message` | 文字 | 必ず |
| `preview.sourceErrors[].sourceId` | 文字 | 必ず |

断り:

- `not_found`: 見つかりません。

### `chat-rules.rollback`

前の版の中身に戻す。新しい版になる。段は `human`。行う前に確かめる。使うパーツ: `rule-versions`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、64 文字まで | 必須 | `{$props.id}` |
| `expected_revision` | 整数、1 から 1000000000 | 必須 | `{$up.revision}` |
| `to_revision` | 整数、1 から 1000000000 | 必須 | `{revision}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `secret_in_content`: 鍵やトークンのような文字が入っているので、保存しませんでした。消してから、もう一度送ってください。
- `rule_review_failed`: ルールの中身が決まりに合わないので、保存していません。
- `revision_conflict`: 開いた後に、別の所で直されています。最新の文を読み直してから、もう一度直してください。
- `revision_not_found`: この版は残っていません。
- `patrol_unavailable`: C++ 版の Cc は、巡回のルールを動かせません。
- `not_found`: 見つかりません。

## 移る先

`#patrol`、`#patrol-defaults`、`#patrol-learning`、`#patrol-runs`、`#rule-log`、`#rule-new`、`#rules`
