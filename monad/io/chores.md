# 過去の雑務 (`chores`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

雑務は依頼窓口にまとまりました。C++ 版の Cc は雑務の記録を持たないので、ここは動きません。

開く所: `/ui#chores`。Cc の画面でだけ開ける

必須パーツ:

- `past-chores`: 確かめていない結果が残っていないかを見ます。

## 読む

### `chores.list`

前に頼んだ雑務と、その結果。段は `read`。使うパーツ: `past-chores`

**C++ の Cc に、まだ口が無い。** 雑務は依頼窓口にまとまり、C++ 版は雑務の記録を持たない。 想定する口: `GET /v1/chores`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `runs[].error` | 文字 (空あり) | 必ず |
| `runs[].id` | 文字 | 必ず |
| `runs[].output` | 文字 | 必ず |
| `runs[].prompt` | 文字 | 必ず |
| `runs[].provider` | `claude` `codex` | 必ず |
| `runs[].spawn_id` | 文字 (空あり) | 必ず |
| `runs[].status` | `queued` `running` `succeeded` `failed` `interrupted` `acknowledged` `continuing` `continued` | 必ず |

1 件も無い時: 「過去の雑務はありません。」

## 行う

### `chores.choose`

終わった雑務を確かめた印にするか、続きを始める。段は `human`。行う前に確かめる。使うパーツ: `past-chores`

**C++ の Cc に、まだ口が無い。** Cc はセッションを起こさない決まりなので、続きを始める手が C++ 版には無い。 想定する口: `POST /v1/chores/:id/choice`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |
| `action` | `ok` `continue` | 必須 | `ok`、`continue` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `not_found`: 見つかりません。

## 移る先

`#desk`
