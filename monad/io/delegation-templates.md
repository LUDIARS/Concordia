# 委託のテンプレート (`delegation-templates`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

AI に作業を頼む時の、決まった頼み方の一覧です。C++ 版の Cc はセッションを起こさないので、ここは動きません。各自の Nexus の側にあります。

開く所: `/ui#delegation-templates`。Cc の画面でだけ開ける

必須パーツ:

- `template-list`: 繰り返し頼む作業を、決まった頼み方で始めます。

## 読む

### `delegation.templates`

委託のテンプレートの一覧。止めた物も入る。段は `read`。使うパーツ: `template-list`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `GET /v1/delegation/templates/all`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `templates[].call_name` | 文字 | 必ず |
| `templates[].call_only` | 真偽 | 必ず |
| `templates[].category` | `employee` `freelancer` `parttimer` `test-qa` | 必ず |
| `templates[].description` | 文字 | 必ず |
| `templates[].emoji` | 文字 | 必ず |
| `templates[].forum_tag` | 真偽 | 必ず |
| `templates[].id` | 文字 | 必ず |
| `templates[].is_active` | 真偽 | 必ず |
| `templates[].model` | 文字 (空あり) | 必ず |
| `templates[].sort_order` | 整数 | 必ず |
| `templates[].target_provider` | `claude` `codex` `codex-sdk` `gemini` `agy` `grok` `gemma4-12` | 必ず |
| `templates[].title` | 文字 | 必ず |
| `templates[].updated_at` | 時刻 (ミリ秒) | 必ず |

1 件も無い時: 「当たるテンプレートはありません。」

断り:

- `invalid_category`: その役割はありません。

## 行う

### `delegation.duplicate-template`

テンプレートの写しを作る。呼び名は重ならないように付け直す。段は `human`。行う前に確かめる。使うパーツ: `template-list`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `POST /v1/delegation/templates/:id/duplicate`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、128 文字まで | 必須 | `{id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `template.title` | 文字 | 必ず |

断り:

- `not_found`: 見つかりません。

### `delegation.stop-template`

委託のテンプレートを使えなくする。段は `human`。行う前に確かめる。使うパーツ: `template-list`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `DELETE /v1/delegation/templates/:id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、128 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。

### `delegation.add-template`

委託のテンプレートを作る。呼び名を省くと、題から付ける。段は `human`。使うパーツ: `template-add`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `POST /v1/delegation/templates`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `call_name` | 文字、64 文字まで | 任意 | 入力欄「呼び名」 |
| `title` | 文字、200 文字まで | 任意 | 入力欄「題」 |
| `description` | 文字、2000 文字まで | 任意 | 入力欄「説明」 |
| `target_provider` | `claude` `codex` `codex-sdk` `gemini` `agy` `grok` `gemma4-12` | 必須 | 入力欄「動かす AI」 |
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

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `template.call_name` | 文字 | 必ず |
| `template.title` | 文字 | 必ず |

断り:

- `invalid_body`: 入れた中身の形が違います。
- `invalid_forum_tag`: フォーラムから始められるテンプレートは 10 個までで、値を入れる欄のある物は選べません。

入力の定義 (input_schema) と実行時の設定 (runtime_options) は、形の決まらない組なので、この入力には入れていない。

### `delegation.sync-forum-tags`

Discord のフォーラムのタグを、テンプレートに合わせる。段は `human`。行う前に確かめる。使うパーツ: `template-forum-tags`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `POST /v1/delegation/forum-tags/sync`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `tags` | 文字の並び | 必ず |

断り:

- `discord_forum_sync_unavailable`: Discord のフォーラムにつながっていません。
- `discord_forum_sync_failed`: Discord のフォーラムのタグを合わせられませんでした。

## 移る先

`#delegation-template`、`/delegation`
