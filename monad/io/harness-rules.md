# 共通ルール (`harness-rules`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

AI への依頼を受けてよいかを判断する時に、いつも読む文です。「許す」は受けてよい事、「止める」は断る事を書きます。初めからある物は、直すか無効にするかだけができます。

開く所: `/ui#harness-rules`。Cc の画面でだけ開ける

必須パーツ:

- `harness-rule-list`: いま何を止め、何を許しているかを確かめます。
- `harness-rule-add`: 止めたい事が起きた時に、すぐ足します。

## 読む

### `harness-rules.list`

共通ルールの全部 (無効の物も)。team_id・department_id を渡すと、全体の物とそこの物。段は `read`。使うパーツ: `harness-rule-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `all` | `1` | 必須 | `1` |
| `team_id` | 文字、200 文字まで | 任意 | `{$props.team}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `rules[].builtin` | 真偽 | 必ず |
| `rules[].description` | 文字 | 必ず |
| `rules[].enabled` | 真偽 | 必ず |
| `rules[].id` | 文字 | 必ず |
| `rules[].kind` | `allow` `block` | 必ず |
| `rules[].sort_order` | 整数 | 必ず |
| `rules[].team_id` | 文字 (空あり) | 必ず |
| `rules[].title` | 文字 | 必ず |
| `rules[].updated_at` | 時刻 (ミリ秒) | 必ず |

1 件も無い時: 「ルールはまだありません。」、「全体のルールはありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

## 行う

### `harness-rules.edit`

共通ルールを直す・有効と無効を切り替える。段は `human`。行う前に確かめる。使うパーツ: `harness-rule`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `kind` | `allow` `block` | 任意 | 入力欄「どうするか」 |
| `title` | 文字、120 文字まで | 任意 | 入力欄「題」 |
| `description` | 文字、8000 文字まで | 任意 | 入力欄「ルールの文」 |
| `sort_order` | 整数、-1000000 から 1000000 | 任意 | 入力欄「並び順」 |
| `id` | 文字、200 文字まで | 必須 | `{$props.rule.id}` |
| `enabled` | 真偽 | 任意 | `false`、`true` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `secret_in_content`: 鍵やトークンのような文字が入っているので、保存しませんでした。消してから、もう一度送ってください。
- `not_found`: 見つかりません。

### `harness-rules.remove`

共通ルールを消す。初めからある物は消せない。段は `human`。行う前に確かめる。使うパーツ: `harness-rule`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.rule.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `not_found`: 見つかりません。
- `builtin_cannot_delete`: 初めからある物は消せません。無効にしてください。

### `harness-rules.add`

共通ルールを足す。段は `human`。使うパーツ: `harness-rule-add`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `kind` | `allow` `block` | 必須 | 入力欄「どうするか」 |
| `title` | 文字、120 文字まで | 任意 | 入力欄「題」 |
| `description` | 文字、8000 文字まで | 必須 | 入力欄「ルールの文」 |
| `sort_order` | 整数、-1000000 から 1000000 | 任意 | 入力欄「並び順」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `secret_in_content`: 鍵やトークンのような文字が入っているので、保存しませんでした。消してから、もう一度送ってください。

## 移る先

`#inject-manuals`、`#inject-sources`、`#use-cases`
