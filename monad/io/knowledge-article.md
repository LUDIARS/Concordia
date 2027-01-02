# 記事 1 件 (`knowledge-article`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#knowledge-article`

受け取る値 (`#knowledge-article?名前=値`): `id`

必須パーツ:

- `article-review`: 裏付けと反例を読んでから、採用するかを決めます。

## 読む

### `knowledge.articles`

取り込んだ記事と評価。段は `read`。使うパーツ: `article-review`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `articles[].actions` | 文字の並び | 必ず |
| `articles[].attempts` | 整数 | 必ず |
| `articles[].category` | 文字 (空あり) | 必ず |
| `articles[].decision` | `adopt` `skill` `skip` (空あり) | 必ず |
| `articles[].documents` | 文字の並び | 必ず |
| `articles[].error` | 文字 (空あり) | 必ず |
| `articles[].held` | 真偽 | 必ず |
| `articles[].id` | 整数 | 必ず |
| `articles[].report` | 文字 (空あり) | 必ず |
| `articles[].state` | `open` `review` `done` | 必ず |
| `articles[].title` | 文字 | 必ず |
| `articles[].url` | 文字 | 必ず |
| `articles[].verdict` | 文字 (空あり) | 必ず |

1 件も無い時: 「この記事はありません。」

断り:

- `knowledge_flow_unavailable`: この Cc では、記事の取り込みを使えません。

## 行う

### `knowledge.adopt`

記事を採用する。段は `human`。行う前に確かめる。使うパーツ: `article-review`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、20 文字まで | 必須 | `{id\|truncate:20}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `knowledge_flow_disabled`: この Cc では、記事の取り込みを切っています。

### `knowledge.skill`

記事をスキルにする。段は `human`。行う前に確かめる。使うパーツ: `article-review`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、20 文字まで | 必須 | `{id\|truncate:20}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `knowledge_flow_disabled`: この Cc では、記事の取り込みを切っています。

### `knowledge.skip`

記事を見送る。段は `human`。行う前に確かめる。使うパーツ: `article-review`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、20 文字まで | 必須 | `{id\|truncate:20}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `knowledge_flow_disabled`: この Cc では、記事の取り込みを切っています。

### `knowledge.retry`

記事の処理をやり直す。段は `human`。行う前に確かめる。使うパーツ: `article-review`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、20 文字まで | 必須 | `{id\|truncate:20}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `knowledge_flow_disabled`: この Cc では、記事の取り込みを切っています。

## 移る先

`#knowledge`、`/v1/knowledge-flow/articles/{id}/knowledge.md`、`/v1/knowledge-flow/articles/{id}/procedure.md`、`/v1/knowledge-flow/articles/{id}/skill.md`
