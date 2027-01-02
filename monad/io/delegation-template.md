# 委託のテンプレート 1 件 (`delegation-template`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc はセッションを起こさないので、ここは動きません。各自の Nexus の側にあります。

開く所: `/ui#delegation-template`。Cc の画面でだけ開ける

受け取る値 (`#delegation-template?名前=値`): `id`

必須パーツ:

- `template-detail`: 頼む文を確かめてから始めます。
- `template-overrides`: ある機械だけ違う動きをするわけを見ます。

## 読む

### `delegation.template`

委託のテンプレート 1 件。段は `read`。使うパーツ: `template-detail`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `GET /v1/delegation/templates/:id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、128 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `template.call_name` | 文字 | 必ず |
| `template.call_only` | 真偽 | 必ず |
| `template.category` | `employee` `freelancer` `parttimer` `test-qa` | 必ず |
| `template.created_at` | 時刻 (ミリ秒) | 必ず |
| `template.default_cwd` | 文字 (空あり) | 必ず |
| `template.default_options` | 形の決まらない値 | 必ず |
| `template.description` | 文字 | 必ず |
| `template.emoji` | 文字 | 必ず |
| `template.forum_tag` | 真偽 | 必ず |
| `template.id` | 文字 | 必ず |
| `template.input_schema` | 並び | 必ず |
| `template.input_schema[].default` | 形の決まらない値 | 無い時がある |
| `template.input_schema[].description` | 文字 | 無い時がある |
| `template.input_schema[].name` | 文字 | 必ず |
| `template.input_schema[].required` | 真偽 | 必ず |
| `template.input_schema[].type` | `string` `number` `boolean` | 必ず |
| `template.is_active` | 真偽 | 必ず |
| `template.model` | 文字 (空あり) | 必ず |
| `template.project` | 文字 (空あり) | 必ず |
| `template.prompt_template` | 文字 | 必ず |
| `template.sort_order` | 整数 | 必ず |
| `template.target_provider` | `claude` `codex` `codex-sdk` `gemini` `agy` `grok` `gemma4-12` | 必ず |
| `template.title` | 文字 | 必ず |
| `template.updated_at` | 時刻 (ミリ秒) | 必ず |

1 件も無い時: 「入れる値はありません。」

断り:

- `not_found`: 見つかりません。

### `delegation.overrides`

テンプレートの、機械の種類や拠点ごとの上書き。段は `read`。使うパーツ: `template-overrides`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `GET /v1/delegation/templates/:id/overrides`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、128 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `overrides[].id` | 文字 | 必ず |
| `overrides[].is_active` | 真偽 | 必ず |
| `overrides[].patch` | 形の決まらない値 | 必ず |
| `overrides[].scope_key` | 文字 | 必ず |
| `overrides[].scope_kind` | `platform` `site` | 必ず |

1 件も無い時: 「上書きはありません。」

断り:

- `not_found`: 見つかりません。

### `delegation.portable-template`

テンプレートを、ほかの Cc へ写せる形で読む。段は `read`。使うパーツ: `template-copy`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `GET /v1/delegation/templates/:id/export`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、128 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `delegation` | 形の決まらない値 | 必ず |

断り:

- `not_found`: 見つかりません。

## 行う

### `delegation.edit-template`

委託のテンプレートを直す。段は `human`。使うパーツ: `template-form`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `PATCH /v1/delegation/templates/:id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `title` | 文字、200 文字まで | 任意 | 入力欄「題」 |
| `description` | 文字、2000 文字まで | 任意 | 入力欄「説明」 |
| `target_provider` | `claude` `codex` `codex-sdk` `gemini` `agy` `grok` `gemma4-12` | 任意 | 入力欄「動かす AI」 |
| `model` | 文字 (空あり)、120 文字まで | 任意 | 入力欄「モデル」 |
| `default_cwd` | 文字 (空あり)、1000 文字まで | 任意 | 入力欄「作業の場所」 |
| `project` | 文字 (空あり)、200 文字まで | 任意 | 入力欄「プロジェクト」 |
| `category` | `employee` `freelancer` `parttimer` `test-qa` | 任意 | 入力欄「役割」 |
| `sort_order` | 整数 | 任意 | 入力欄「並び順」 |
| `prompt_template` | 文字、20000 文字まで | 任意 | 入力欄「頼む文」 |
| `emoji` | 文字、8 文字まで | 任意 | 入力欄「絵文字」 |
| `is_active` | 真偽 | 任意 | 入力欄「使える」 |
| `call_only` | 真偽 | 任意 | 入力欄「ほかの AI から呼ぶだけにする」 |
| `forum_tag` | 真偽 | 任意 | 入力欄「Discord のフォーラムの投稿から始められる」 |
| `id` | 文字、128 文字まで | 必須 | `{$props.template.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。
- `invalid_body`: 入れた中身の形が違います。
- `invalid_forum_tag`: フォーラムから始められるテンプレートは 10 個までで、値を入れる欄のある物は選べません。

入力の定義 (input_schema) と実行時の設定 (runtime_options) は、形の決まらない組なので、この入力には入れていない。

### `session-talk.start`

新しいセッションを起こす。段は `human`。行う前に確かめる。使うパーツ: `template-start`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、各自の Nexus の側で始める。作業を頼む時は「依頼窓口」を使う。 想定する口: `POST /v1/admin/spawn-session`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `model_tier` | `ultra` `high` `medium` `low` | 任意 | 入力欄「モデルの水準」 |
| `project` | 文字、100 文字まで | 任意 | 入力欄「プロジェクト」 |
| `branch` | 文字、300 文字まで | 任意 | 入力欄「枝」 |
| `worktree` | 真偽 | 任意 | 入力欄「別の作業フォルダに分ける」 |
| `cwd` | 文字、1000 文字まで | 任意 | 入力欄「作業の場所」 |
| `prompt` | 文字、20000 文字まで | 任意 | 入力欄「足して頼むこと」 |
| `mode` | `tab` `window` | 任意 | 入力欄「開き方」 |
| `template` | 文字、200 文字まで | 任意 | `{$props.template.call_name}` |
| `inject_prompt` | 真偽 | 任意 | `true` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `branch` | 文字 (空あり) | 無い時がある |
| `cwd` | 文字 (空あり) | 無い時がある |
| `run_id` | 文字 | 無い時がある |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `invalid_body`: 入れた中身の形が違います。
- `not_found`: 見つかりません。

args はひな形の引数、options は実行時の設定で、どちらも欄の名前がひな形で決まる ({名前: 値})。宣言の画面からは渡さない。

### `delegation.remove-override`

上書きを 1 つ消す。段は `human`。行う前に確かめる。使うパーツ: `template-overrides`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `DELETE /v1/delegation/templates/:id/overrides/:override_id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、128 文字まで | 必須 | `{$props.id}` |
| `override_id` | 文字、128 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。

### `delegation.put-override`

上書きを保存する。同じ対象の前の上書きと入れ替える。段は `human`。行う前に確かめる。使うパーツ: `template-overrides`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `PUT /v1/delegation/templates/:id/overrides`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `scope_kind` | `platform` `site` | 必須 | 入力欄「対象」 |
| `scope_key` | 文字、128 文字まで | 必須 | 入力欄「機械の種類か、拠点の ID」 |
| `target_provider` | `claude` `codex` `codex-sdk` `gemini` `agy` `grok` `gemma4-12` | 任意 | 入力欄「動かす AI」 |
| `model` | 文字、120 文字まで | 任意 | 入力欄「モデル」 |
| `default_cwd` | 文字、1000 文字まで | 任意 | 入力欄「作業の場所」 |
| `active` | `on` `off` | 任意 | 入力欄「使えるか」 |
| `id` | 文字、128 文字まで | 必須 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。
- `invalid_body`: 入れた中身の形が違います。
- `invalid_override`: この上書きは使えません。

Node 版は patch の組で受ける。画面の空の欄を「変えない」として送れるように、欄ごとに受ける。

## 移る先

`#delegation-templates`、`/delegation`
