# 巡回の走った記録 1 件 (`patrol-run`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc は巡回を動かさないので、記録はありません。

開く所: `/ui#patrol-run`

受け取る値 (`#patrol-run?名前=値`): `id`

必須パーツ:

- `patrol-run-detail`: なぜその話題を選んだか、届いたかを調べます。

## 読む

### `patrol.run`

巡回の走った記録 1 件。段は `read`。使うパーツ: `patrol-run-detail`

**C++ の Cc に、まだ口が無い。** 話題を選んで投稿する巡回は AI を使うので、C++ 版の Cc では動かさないと決めている。 想定する口: `GET /v1/rules/runs/:id`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、100 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `conversation.expires_at` | 時刻 (秒) | 無い時がある |
| `conversation.inbound` | 並び | 無い時がある |
| `conversation.reply_count` | 整数 | 無い時がある |
| `conversation.status` | `open` `closed` | 無い時がある |
| `conversation.unprompted_count` | 整数 | 無い時がある |
| `rule_version.revision` | 整数 | 無い時がある |
| `run.channel` | 文字 | 必ず |
| `run.chat_message_id` | 整数 (空あり) | 必ず |
| `run.decision.candidateCount` | 整数 | 無い時がある |
| `run.decision.knowledge` | 並び | 無い時がある |
| `run.decision.knowledge[].path` | 文字 (空あり) | 無い時がある |
| `run.decision.knowledge[].repo` | 文字 (空あり) | 無い時がある |
| `run.decision.knowledge[].scope` | `hq` `public` | 無い時がある |
| `run.decision.knowledge[].title` | 文字 | 無い時がある |
| `run.decision.knowledge[].url` | 文字 (空あり) | 無い時がある |
| `run.delivery_ref` | 文字 (空あり) | 必ず |
| `run.error_code` | 文字 (空あり) | 必ず |
| `run.llm_calls` | 整数 | 必ず |
| `run.material.excerpt` | 文字 | 無い時がある |
| `run.material.title` | 文字 | 無い時がある |
| `run.material.url` | 文字 | 無い時がある |
| `run.reason` | 文字 (空あり) | 必ず |
| `run.render_attempts` | 整数 | 必ず |
| `run.rendered_text` | 文字 (空あり) | 必ず |
| `run.status` | `claimed` `material_selected` `rendering` `rendered` `delivery_pending` `delivered` `delivery_unknown` `skipped` `failed` | 必ず |
| `run.trigger_key` | 文字 | 必ず |

断り:

- `not_found`: 見つかりません。

## 移る先

`#patrol-runs`
