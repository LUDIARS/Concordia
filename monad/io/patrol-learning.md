# 巡回の学びの記録 (`patrol-learning`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc は巡回を動かさないので、学びの記録はありません。

開く所: `/ui#patrol-learning`

受け取る値 (`#patrol-learning?名前=値`): `id`

必須パーツ:

- `patrol-learning-log`: 会話から何を学び、決まりをどう変えたかを確かめます。

## 読む

### `patrol.learning`

巡回のルールが、会話から学んだ記録。段は `read`。使うパーツ: `patrol-learning-log`

**C++ の Cc に、まだ口が無い。** 話題を選んで投稿する巡回は AI を使うので、C++ 版の Cc では動かさないと決めている。 想定する口: `GET /v1/rules/:id/learning`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、64 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `runs[].applied.learned_instructions` | 文字 | 無い時がある |
| `runs[].applied.learned_keywords` | 文字の並び | 無い時がある |
| `runs[].applied.prefer_genres` | 文字の並び | 無い時がある |
| `runs[].applied.prefer_ratio` | 数 | 無い時がある |
| `runs[].applied.root_limit_per_day` | 整数 | 無い時がある |
| `runs[].applied.tick_sec` | 整数 | 無い時がある |
| `runs[].applied.topic_keywords` | 文字の並び | 無い時がある |
| `runs[].day` | 文字 | 必ず |
| `runs[].fragment_count` | 整数 | 必ず |
| `runs[].proposal.summary` | 文字 | 無い時がある |
| `runs[].reason` | 文字 (空あり) | 必ず |
| `runs[].revision` | 整数 (空あり) | 必ず |
| `runs[].run_id` | 文字 | 必ず |
| `runs[].sources` | 並び | 無い時がある |
| `runs[].sources[].created_at` | 時刻 (秒) | 無い時がある |
| `runs[].sources[].kind` | `message` `conversation` | 無い時がある |
| `runs[].sources[].replies` | 文字の並び | 無い時がある |
| `runs[].sources[].reply_to_text` | 文字 (空あり) | 無い時がある |
| `runs[].sources[].signal.bad` | 整数 | 無い時がある |
| `runs[].sources[].signal.fine` | 整数 | 無い時がある |
| `runs[].sources[].signal.reactors` | 整数 | 無い時がある |
| `runs[].sources[].signal.replies` | 整数 | 無い時がある |
| `runs[].sources[].text` | 文字 (空あり) | 無い時がある |
| `runs[].status` | `applied` `skipped` `rejected` `failed` | 必ず |

1 件も無い時: 「まだ学んでいません。毎日 4 時を過ぎると、1 回学びます。」

断り:

- `not_found`: 見つかりません。

## 移る先

`#rules`
