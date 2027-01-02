# 作業の手引き (`inject-manuals`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

委託で始めるセッションに、作業の種類に合わせて渡す文です。種類は、ひな形の名前と題から決まります。

開く所: `/ui#inject-manuals`。Cc の画面でだけ開ける

必須パーツ:

- `inject-manual-list`: 種類ごとの仕事の進め方を直します。

## 読む

### `inject-manuals.list`

作業の種類ごとに差し込む手引き。段は `read`。使うパーツ: `inject-manual-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `manuals[].content` | 文字 | 必ず |
| `manuals[].kind` | 文字 | 必ず |
| `manuals[].updated_at` | 時刻 (ミリ秒) | 必ず |

1 件も無い時: 「手引きはまだありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

## 行う

### `inject-manuals.put`

手引きを直す。段は `human`。使うパーツ: `inject-manual-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `content` | 文字、32768 文字まで | 必須 | 入力欄「渡す文」 |
| `kind` | 文字、40 文字まで | 必須 | `{kind}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `secret_in_content`: 鍵やトークンのような文字が入っているので、保存しませんでした。消してから、もう一度送ってください。
- `content_too_large`: 文が長すぎます。短くしてください。

## 移る先

`#harness-rules`、`#inject-sources`、`#use-cases`
