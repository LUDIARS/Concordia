# 作業ログ (`work-logs`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

セッションの終わりと引き継ぎの時に書かれた記録です。作業ログは各自の PC のフォルダにあるので、C++ 版の Cc では出ません。

開く所: `/ui#work-logs`

必須パーツ:

- `work-log-list`: 前の仕事の続きをする前に、何をしたかを探します。

## 読む

### `work-logs.list`

作業ログの一覧と、プロジェクトごとの件数。段は `read`。使うパーツ: `work-log-list`

**C++ の Cc に、まだ口が無い。** 作業ログは各自の PC のフォルダにあり、Cc は個人の PC を読まない決まりなので、各自の Nexus の側にある。 想定する口: `GET /v1/session-logs`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `project` | 文字、200 文字まで | 任意 | `{$state.project}` |
| `limit` | 文字、4 文字まで | 任意 | `500` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `entries[].excerpt` | 文字 | 必ず |
| `entries[].id` | 文字 | 必ず |
| `entries[].mtime` | 時刻 (秒) | 必ず |
| `entries[].projects` | 文字の並び | 必ず |
| `entries[].sections` | 文字の並び | 必ず |
| `entries[].title` | 文字 | 必ず |
| `projects` | 並び | 必ず |
| `projects[].count` | 整数 | 必ず |
| `projects[].name` | 文字 | 必ず |
| `root` | 文字 (空あり) | 必ず |
| `total` | 整数 | 必ず |

1 件も無い時: 「当たる作業ログはありません。」

C++ の口は、いつも空の並びを返す。

## 移る先

`#work-log`
