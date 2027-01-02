# 置き場の中 (`library-place`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc は各自の PC を読まないので、組織の辞書のスキルだけを出し、退避と整理は動きません。

開く所: `/ui#library-place`。Cc の画面でだけ開ける

受け取る値 (`#library-place?名前=値`): `source`

必須パーツ:

- `library-blocks`: 使わない物を見つけて退避します。
- `library-archived`: 退避した物を、要る時に戻します。

## 読む

### `library.list`

メモリとスキルの置き場と、その中身の一覧。段は `read`。使うパーツ: `library-blocks`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `source` | 文字、300 文字まで | 任意 | `{$props.source}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `sources[].blocks[].description` | 文字 | 必ず |
| `sources[].blocks[].flags.duplicateName` | 真偽 | 無い時がある |
| `sources[].blocks[].flags.orphanFile` | 真偽 | 無い時がある |
| `sources[].blocks[].flags.orphanIndex` | 真偽 | 無い時がある |
| `sources[].blocks[].flags.oversize` | 真偽 | 無い時がある |
| `sources[].blocks[].flags.poison` | 文字の並び | 無い時がある |
| `sources[].blocks[].flags.stale` | 真偽 | 無い時がある |
| `sources[].blocks[].id` | 文字 | 必ず |
| `sources[].blocks[].line_count` | 整数 | 必ず |
| `sources[].blocks[].mtime` | 時刻 (秒) | 必ず |
| `sources[].blocks[].name` | 文字 | 必ず |
| `sources[].blocks[].relPath` | 文字 | 必ず |
| `sources[].blocks[].size_bytes` | 整数 | 必ず |
| `sources[].blocks[].sourceId` | 文字 | 必ず |
| `sources[].blocks[].title` | 文字 | 必ず |
| `sources[].id` | 文字 | 必ず |
| `sources[].label` | 文字 | 必ず |

1 件も無い時: 「この置き場はありません。」、「当たる物はありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

C++ 版の Cc は、各自の PC を読まない。返すのは、組織の辞書にあるスキルだけ。

### `library.archived`

置き場の、退避した物の控え。段は `read`。使うパーツ: `library-archived`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `source` | 文字、300 文字まで | 必須 | `{$props.source}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `archived[].archivedAs` | 文字 (空あり) | 必ず |
| `archived[].blockId` | 文字 | 必ず |
| `archived[].name` | 文字 | 必ず |
| `archived[].reason` | 文字 | 無い時がある |
| `archived[].ts` | 時刻 (秒) | 必ず |

1 件も無い時: 「退避した物はありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。
- `source not found`: この置き場は見つかりません。

## 行う

### `library.analyze`

置き場の中の食い違いと、まとめ方を AI に見てもらう。何も変えない。段は `human`。行う前に確かめる。使うパーツ: `library-advice`

**C++ の Cc に、まだ口が無い。** Cc は個人の PC の物を読まず、動かさない決まりなので、整理は各自の Nexus の側で行う。 想定する口: `POST /v1/library/analyze`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `home` | 文字、300 文字まで | 必須 | `{$props.source}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `disabled` | 真偽 | 必ず |
| `suggestions[].blockIds` | 文字の並び | 必ず |
| `suggestions[].kind` | `contradiction` `merge` `archive` `shorten` `split` | 必ず |
| `suggestions[].message` | 文字 | 必ず |
| `suggestions[].rationale` | 文字 | 無い時がある |

断り:

- `source not found`: この置き場は見つかりません。
- `claude_failed`: AI の返事を読めませんでした。少し待って、もう一度行ってください。

### `library.archive`

メモリかスキルを退避する。apply が無ければ、何をするかだけを返す。段は `human`。行う前に確かめる。使うパーツ: `library-blocks`

**C++ の Cc に、まだ口が無い。** Cc は個人の PC の物を読まず、動かさない決まりなので、整理は各自の Nexus の側で行う。 想定する口: `POST /v1/library/archive`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `blocks` | 並び | 必須 | `[{"sourceId":"{sourceId}","name":"{name}"}]` |
| `apply` | 真偽 | 任意 | `false`、`true` |
| `reason` | 文字、500 文字まで | 任意 | 入力欄「退避する訳」 |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `items[].action` | `move-and-deindex` `deindex-only` `move` | 必ず |
| `items[].blockId` | 文字 | 必ず |
| `items[].name` | 文字 | 必ず |
| `items[].ok` | 真偽 | 必ず |
| `items[].warnings` | 文字の並び | 必ず |

断り:

- `no resolvable blocks`: 退避する物が見つかりません。

### `library.restore`

退避した物を、元の所へ戻す。段は `human`。行う前に確かめる。使うパーツ: `library-archived`

**C++ の Cc に、まだ口が無い。** Cc は個人の PC の物を読まず、動かさない決まりなので、整理は各自の Nexus の側で行う。 想定する口: `POST /v1/library/restore`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `blocks` | 並び | 必須 | `[{"sourceId":"{$props.source}","blockId":"{blockId}"}]` |

答えの中身は使わない。行えたかどうかだけを見る。

## 移る先

`#library`、`#library-file`
