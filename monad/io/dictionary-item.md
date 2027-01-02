# 辞書の 1 件 (`dictionary-item`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#dictionary-item`

受け取る値 (`#dictionary-item?名前=値`): `kind`、`name`

必須パーツ:

- `dictionary-content`: 何が書いてあるかを読み、困った時は前の版に戻します。
- `dictionary-item-sites`: 新しい版が行き渡ったかを見ます。

## 読む

### `dictionary.get`

辞書の 1 件の中身と版の履歴。段は `read`。使うパーツ: `dictionary-content`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `kind` | 文字、20 文字まで | 必須 | `{$props.kind}` |
| `name` | 文字、200 文字まで | 必須 | `{$props.name}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `item.content` | 文字 | 必ず |
| `item.created_at` | 時刻 (ミリ秒) | 必ず |
| `item.executable` | 真偽 | 必ず |
| `item.kind` | `hook` `inject` `rule` `setting` `skill` `template` `tool` | 必ず |
| `item.removed` | 真偽 | 必ず |
| `item.size_bytes` | 整数 | 必ず |
| `item.summary` | 文字 | 必ず |
| `item.title` | 文字 | 必ず |
| `item.version` | 整数 | 必ず |
| `versions[].actor` | 文字 (空あり) | 必ず |
| `versions[].created_at` | 時刻 (ミリ秒) | 必ず |
| `versions[].kind` | `hook` `inject` `rule` `setting` `skill` `template` `tool` | 必ず |
| `versions[].note` | 文字 (空あり) | 必ず |
| `versions[].removed` | 真偽 | 必ず |
| `versions[].version` | 整数 | 必ず |

断り:

- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。
- `not_found`: 見つかりません。

### `dictionary.installs`

誰がどの版を入れているか。段は `read`。使うパーツ: `dictionary-item-sites`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `kind` | 文字、20 文字まで | 任意 | `{$props.kind}` |
| `name` | 文字、200 文字まで | 任意 | `{$props.name}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `sites[].items[].declined_reason` | 文字 (空あり) | 必ず |
| `sites[].items[].declined_version` | 整数 (空あり) | 必ず |
| `sites[].items[].installed_at` | 時刻 (ミリ秒) (空あり) | 必ず |
| `sites[].items[].installed_version` | 整数 (空あり) | 必ず |
| `sites[].items[].name` | 文字 | 必ず |
| `sites[].items[].state` | `current` `outdated` `orphaned` `declined` `removed` | 必ず |
| `sites[].name` | 文字 (空あり) | 必ず |
| `sites[].site_id` | 文字 | 必ず |

1 件も無い時: 「まだ、だれも返事をしていません。」

断り:

- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

## 行う

### `dictionary.restore`

前の版へ戻す。段は `human`。行う前に確かめる。使うパーツ: `dictionary-content`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `kind` | 文字、20 文字まで | 必須 | `{$props.kind}` |
| `name` | 文字、200 文字まで | 必須 | `{$props.name}` |
| `version` | 整数、1 から 1000000 | 必須 | `{version}` |
| `expected_version` | 整数、0 から 1000000 | 必須 | `{$reads.one.item.version}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `version_conflict`: ほかの人が先に新しい版を出しました。読み直してください。
- `edit_elsewhere`: この物は、元の画面で直します。
- `version_not_found`: この版は残っていません。

## 移る先

`#dictionary`、`#dictionary-changes`
