# モデルの設定 (`settings-models`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

委託と走行で選べるモデル。C++ 版の Cc はモデルを選ばないので、ここは動きません。

開く所: `/ui#settings-models`

必須パーツ:

- `model-list`: 新しいモデルを足し、古い物を外します。
- `model-add`: 新しいモデルを足します。

## 読む

### `models.list`

委託と走行で選べるモデルの一覧。all=1 は選べない物も。段は `read`。使うパーツ: `model-list`

**C++ の Cc に、まだ口が無い。** どのモデルを使うかは各自の Nexus の側で決めるので、C++ 版の Cc はモデルの一覧を持たない。 想定する口: `GET /v1/model-catalog`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `all` | `1` | 任意 | `1` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `models[].id` | 文字 | 必ず |
| `models[].is_active` | 真偽 | 必ず |
| `models[].label` | 文字 | 必ず |
| `models[].model_id` | 文字 | 必ず |
| `models[].provider` | `any` `claude` `codex` `gemini` `grok` `gemma4-12` | 必ず |
| `models[].sort_order` | 整数 | 必ず |

1 件も無い時: 「モデルはまだありません。」

## 行う

### `models.update`

モデルを選べる・選べないを変える。段は `human`。使うパーツ: `model-list`

**C++ の Cc に、まだ口が無い。** どのモデルを使うかは各自の Nexus の側で決めるので、C++ 版の Cc はモデルの一覧を持たない。 想定する口: `PATCH /v1/model-catalog/:id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、100 文字まで | 必須 | `{id}` |
| `is_active` | 真偽 | 必須 | `false`、`true` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。

### `models.remove`

モデルを消す。段は `human`。行う前に確かめる。使うパーツ: `model-list`

**C++ の Cc に、まだ口が無い。** どのモデルを使うかは各自の Nexus の側で決めるので、C++ 版の Cc はモデルの一覧を持たない。 想定する口: `DELETE /v1/model-catalog/:id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、100 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。

### `models.create`

モデルを足す。段は `human`。使うパーツ: `model-add`

**C++ の Cc に、まだ口が無い。** どのモデルを使うかは各自の Nexus の側で決めるので、C++ 版の Cc はモデルの一覧を持たない。 想定する口: `POST /v1/model-catalog`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `provider` | `any` `claude` `codex` `gemini` `grok` `gemma4-12` | 必須 | 入力欄「AI」 |
| `model_id` | 文字、120 文字まで | 必須 | 入力欄「渡す名前」 |
| `label` | 文字、120 文字まで | 任意 | 入力欄「見せる名前」 |
| `sort_order` | 整数 | 任意 | 入力欄「並び順」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `create_failed`: 同じ物がもうあるので、足せませんでした。
- `invalid_body`: 入れた中身の形が違います。

## 移る先

`#settings`
