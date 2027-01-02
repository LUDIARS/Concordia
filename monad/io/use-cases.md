# 使い方 (`use-cases`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

部署のセッションが何をするかを決めます。「読むだけ」の使い方を選んだ部署の AI は、ファイルも git も変えられません。どの部署が使うかは、部署の画面で選びます。

開く所: `/ui#use-cases`。Cc の画面でだけ開ける

必須パーツ:

- `use-case-list`: 部署の AI が何をするかを確かめます。
- `use-case-add`: 新しい仕事のさせ方を作ります。

## 読む

### `use-cases.list`

使い方 (部署のセッションが何をするか) の一覧。段は `read`。使うパーツ: `use-case-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `include_archived` | `1` | 任意 | `1` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `use_cases[].archived` | 真偽 | 必ず |
| `use_cases[].format_name` | 文字 | 必ず |
| `use_cases[].id` | 文字 | 必ず |
| `use_cases[].intake_enabled` | 真偽 | 必ず |
| `use_cases[].name` | 文字 | 必ず |
| `use_cases[].summary` | 文字 | 必ず |
| `use_cases[].work_mode` | `edit` `read-only` | 必ず |

1 件も無い時: 「使い方はまだありません。下で、雛形から作ります。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

### `use-cases.formats`

使い方の雛形。段は `read`。使うパーツ: `use-case-add`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `formats` | 並び | 必ず |
| `formats[].intake` | 真偽 | 必ず |
| `formats[].key` | 文字 | 必ず |
| `formats[].name` | 文字 | 必ず |
| `formats[].summary` | 文字 | 必ず |
| `formats[].useRequesterProfile` | 真偽 | 必ず |
| `formats[].workMode` | `edit` `read-only` | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

## 行う

### `use-cases.add`

雛形から使い方を作る。段は `human`。使うパーツ: `use-case-add`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `format` | `chores` `qa` `sparring` `research-report` `planning-adjustment` | 必須 | 入力欄「雛形」 |
| `name` | 文字、100 文字まで | 必須 | 入力欄「名前」 |
| `slug` | 文字、100 文字まで | 必須 | 入力欄「短い名前」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `secret_in_content`: 鍵やトークンのような文字が入っているので、保存しませんでした。消してから、もう一度送ってください。
- `invalid_use_case`: 名前か短い名前の形が違います。短い名前は、英小文字、数字、- で書きます。
- `use_case_slug_taken`: 同じ短い名前の物が、もうあります。

## 移る先

`#harness-rules`、`#inject-manuals`、`#inject-sources`、`#use-case`
