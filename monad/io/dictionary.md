# 組織の辞書 (`dictionary`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

みんなに配っているスキルや決まりです。入れるかどうかは、各自が決めます。

開く所: `/ui#dictionary`

必須パーツ:

- `dictionary-list`: 何を配っていて、どれだけの拠点が入れたかを見ます。

## 読む

### `dictionary.list`

組織の辞書 (スキル・Hook・道具・差し込みの文・設定・テンプレート・ルール)段は `read`。使うパーツ: `dictionary-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `items[].executable` | 真偽 | 必ず |
| `items[].installs.current` | 整数 | 必ず |
| `items[].installs.outdated` | 整数 | 必ず |
| `items[].kind` | `hook` `inject` `rule` `setting` `skill` `template` `tool` | 必ず |
| `items[].name` | 文字 | 必ず |
| `items[].seq` | 整数 | 必ず |
| `items[].summary` | 文字 | 必ず |
| `items[].title` | 文字 | 必ず |
| `items[].version` | 整数 | 必ず |
| `withheld` | 並び | 必ず |
| `withheld[].kind` | `hook` `inject` `rule` `setting` `skill` `template` `tool` | 必ず |
| `withheld[].name` | 文字 | 必ず |
| `withheld[].reason` | 文字 | 必ず |

1 件も無い時: 「配っている物はありません。」

断り:

- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

### `dictionary.installs`

誰がどの版を入れているか。段は `read`。使うパーツ: `dictionary-silent-sites`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `no_reply[].name` | 文字 (空あり) | 必ず |
| `no_reply[].site_id` | 文字 | 必ず |

1 件も無い時: 「どの拠点からも返事が来ています。」

断り:

- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

## 移る先

`#dictionary`、`#dictionary-changes`、`#dictionary-item`
