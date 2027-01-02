# 作業ログ 1 件 (`work-log`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

作業ログは各自の PC のフォルダにあるので、C++ 版の Cc では出ません。

開く所: `/ui#work-log`

受け取る値 (`#work-log?名前=値`): `id`

必須パーツ:

- `work-log`: 何をして、何が残っているかを読みます。

## 読む

### `work-logs.get`

作業ログ 1 件の全文。段は `read`。使うパーツ: `work-log`

**C++ の Cc に、まだ口が無い。** 作業ログは各自の PC のフォルダにあり、Cc は個人の PC を読まない決まりなので、各自の Nexus の側にある。 想定する口: `GET /v1/session-logs/:id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `content_md` | 文字 | 必ず |
| `id` | 文字 | 必ず |
| `mtime` | 時刻 (秒) | 必ず |
| `projects` | 文字の並び | 必ず |
| `size_bytes` | 整数 | 必ず |
| `title` | 文字 | 必ず |

断り:

- `not_found`: 見つかりません。
- `no_session_logs_dir`: 作業ログのフォルダが見つかりません。

## 移る先

`#work-logs`
