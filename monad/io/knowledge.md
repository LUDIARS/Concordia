# 取り込んだ記事 (`knowledge`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#knowledge`。Cc の画面でだけ開ける

必須パーツ:

- `article-list`: 決めるのを待っている記事を見つけます。
- `article-notices`: 届かなかった知らせを送り直します。

## 読む

### `knowledge.articles`

取り込んだ記事と評価。段は `read`。使うパーツ: `article-list`、`article-notices`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `articles` | 並び | 必ず |
| `articles[].category` | 文字 (空あり) | 必ず |
| `articles[].decision` | `adopt` `skill` `skip` (空あり) | 必ず |
| `articles[].error` | 文字 (空あり) | 必ず |
| `articles[].group` | 形の決まらない値 | 無い時がある |
| `articles[].held` | 真偽 | 必ず |
| `articles[].id` | 整数 | 必ず |
| `articles[].size` | 形の決まらない値 | 無い時がある |
| `articles[].state` | `open` `review` `done` | 必ず |
| `articles[].title` | 文字 | 必ず |
| `articles[].url` | 文字 | 必ず |
| `articles[].verdict` | 文字 (空あり) | 必ず |
| `deliveries[].seq` | 整数 | 必ず |
| `deliveries[].state` | `unknown` `failed` `sending` | 必ず |

1 件も無い時: 「受け付けた記事はありません。」、「届かなかった知らせはありません。」

断り:

- `knowledge_flow_unavailable`: この Cc では、記事の取り込みを使えません。

## 行う

### `knowledge.resend`

届かなかった知らせを送り直す。段は `human`。行う前に確かめる。使うパーツ: `article-notices`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、20 文字まで | 必須 | `{seq\|truncate:20}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `knowledge_flow_disabled`: この Cc では、記事の取り込みを切っています。

## 移る先

`#knowledge-article`、`#knowledge-channels`
