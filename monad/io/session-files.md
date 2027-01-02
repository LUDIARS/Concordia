# 会話に付いたファイル (`session-files`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

ファイルはセッションの動いている PC にあるので、C++ 版の Cc では出ません。

開く所: `/ui#session-files`

受け取る値 (`#session-files?名前=値`): `id`、`message`、`index`

必須パーツ:

- `session-attachments`: 人が渡した絵と文書を確かめます。

## 読む

### `session-talk.attachments`

会話に付いたファイルの一覧。段は `read`。使うパーツ: `session-attachments`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `GET /v1/sessions/:id/chat-attachments`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `messages[].author_label` | 文字 | 必ず |
| `messages[].content` | 文字 | 必ず |
| `messages[].files[].index` | 整数 | 必ず |
| `messages[].files[].name` | 文字 | 必ず |
| `messages[].id` | 整数 | 必ず |
| `messages[].ts` | 時刻 (秒) | 必ず |

1 件も無い時: 「付いたファイルはありません。」

断り:

- `not_found`: 見つかりません。

### `session-talk.file`

会話に付いたファイル 1 つの中身。段は `read`。使うパーツ: `session-file`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさず、会話も集めない決まりなので、各自の Nexus の側にある。動いている自分のセッションとは、「会話」の画面で話せる。 想定する口: `GET /v1/sessions/:id/chat-attachments/:message/:index`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |
| `message` | 文字、20 文字まで | 必須 | `{$props.message}` |
| `index` | 文字、2 文字まで | 必須 | `{$props.index}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `content` | 文字 | 無い時がある |
| `kind` | `text` `image` | 必ず |

断り:

- `not_found`: 見つかりません。
- `not_a_file`: これはファイルではありません。

## 移る先

`#session`、`/sessions/{$props.id}`
