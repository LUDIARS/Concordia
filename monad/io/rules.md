# ルール (`rules`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

決まった間隔や出来事で動くルールです。C++ 版の Cc では、話題を選んで投稿する巡回は動かず、定義を直して配るだけです。

開く所: `/ui#rules`。Cc の画面でだけ開ける

必須パーツ:

- `rule-engine-switch`: おかしな投稿が続く時に、全部を止めます。
- `rule-list`: どのルールが有効かを見て、切り替えます。

## 読む

### `settings.state`

運転の設定のまとめ。段は `read`。使うパーツ: `rule-engine-switch`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `rules_enabled` | 真偽 | 必ず |

### `chat-rules.list`

間隔か出来事で動くルールの一覧。段は `read`。使うパーツ: `rule-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `rules[].description` | 文字 (空あり) | 必ず |
| `rules[].enabled` | 真偽 | 必ず |
| `rules[].event_kind` | 文字 (空あり) | 必ず |
| `rules[].execution_mode` | `legacy-observe` `patrol` | 必ず |
| `rules[].id` | 文字 | 必ず |
| `rules[].instructions` | 文字 | 必ず |
| `rules[].removed_at` | 時刻 (秒) (空あり) | 必ず |
| `rules[].revision` | 整数 | 必ず |
| `rules[].subsidiary_id` | 文字 (空あり) | 必ず |
| `rules[].target` | 文字 (空あり) | 必ず |
| `rules[].tick_sec` | 整数 (空あり) | 必ず |
| `rules[].trigger_type` | `tick` `event` | 必ず |

1 件も無い時: 「ルールはありません。」

断り:

- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

### `subsidiaries.list`

子会社と本社内の窓口の一覧。トークンは、あるかどうかだけ。段は `read`。使うパーツ: `rule-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `subsidiaries` | 並び | 必ず |
| `subsidiaries[].display_name` | 文字 | 必ず |
| `subsidiaries[].id` | 文字 | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。

## 行う

### `settings.set`

設定を変える。updates は {キー: 値}。段は `human`。行う前に確かめる。使うパーツ: `rule-engine-switch`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `updates` | 形の決まらない値 | 必須 | `{"runtime.rules_enabled":true}`、`{"runtime.rules_enabled":false}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `rejected`: 入れた値が決まりに合わないので、何も保存していません。
- `admin_settings_disabled`: この Cc では、設定の書き込みを開いていません。
- `persistence_failed`: 保存できませんでした。Cc の記録を確かめてください。

### `chat-rules.toggle`

ルールの入と切を入れ替える。段は `human`。行う前に確かめる。使うパーツ: `rule-list`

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

## 移る先

`#patrol`、`#patrol-defaults`、`#patrol-runs`、`#rule`、`#rule-log`、`#rule-new`、`#rules`
