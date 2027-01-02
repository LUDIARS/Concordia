# 拠点のパートタイマー (`delegation-sites`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

拠点では、時刻で始まる作業 (パートタイマー) を、決めるまで動かしません。C++ 版の Cc はセッションを起こさないので、ここは動きません。各自の Nexus の側にあります。

開く所: `/ui#delegation-sites`。Cc の画面でだけ開ける

受け取る値 (`#delegation-sites?名前=値`): `site`

必須パーツ:

- `site-parttimers`: 使いたい拠点だけで、時刻で始まる作業を動かします。

## 読む

### `federation.sites`

登録してある拠点と、つながっているか。段は `read`。使うパーツ: `site-parttimer-pick`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `sites` | 並び | 必ず |
| `sites[].name` | 文字 (空あり) | 必ず |
| `sites[].site_id` | 文字 | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `federation_unavailable`: この Cc は拠点の接続を受けていません。

### `delegation.site-defaults`

拠点ごとの、パートタイマーを動かすかの既定と例外。段は `read`。使うパーツ: `site-parttimers`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `GET /v1/delegation/site-category-defaults/:site/parttimer`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `site` | 文字、64 文字まで | 必須 | `{$props.site}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `default_active` | 真偽 | 必ず |
| `default_configured` | 真偽 | 必ず |
| `templates[].call_name` | 文字 | 必ず |
| `templates[].effective_active` | 真偽 | 必ず |
| `templates[].exception` | 真偽 (空あり) | 必ず |
| `templates[].id` | 文字 | 必ず |
| `templates[].template_active` | 真偽 | 必ず |
| `templates[].title` | 文字 | 必ず |

1 件も無い時: 「パートタイマーのテンプレートはありません。」

断り:

- `invalid_scope`: 拠点の ID の書き方が違います。

## 行う

### `delegation.set-site-default`

拠点の既定を変える。null で組み込みの既定に戻す。段は `human`。行う前に確かめる。使うパーツ: `site-parttimers`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `PUT /v1/delegation/site-category-defaults/:site/parttimer`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `site` | 文字、64 文字まで | 必須 | `{$props.site}` |
| `is_active` | 真偽 (空あり) | 必須 | `true`、`false`、`null` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `invalid_body`: 入れた中身の形が違います。

### `delegation.set-site-template`

その拠点だけの例外を決める。null で既定に従う。段は `human`。使うパーツ: `site-parttimers`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、委託のテンプレートと走行は、各自の Nexus の側にある。 想定する口: `PUT /v1/delegation/site-category-defaults/:site/parttimer/templates/:id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `site` | 文字、64 文字まで | 必須 | `{$props.site}` |
| `id` | 文字、128 文字まで | 必須 | `{id}` |
| `enabled` | 真偽 (空あり) | 必須 | `true`、`false`、`null` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `invalid_body`: 入れた中身の形が違います。
- `not_found`: 見つかりません。

## 移る先

`#delegation-sites`
