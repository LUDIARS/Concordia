# 巡回の走った記録 (`patrol-runs`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

C++ 版の Cc は巡回を動かさないので、記録はありません。

開く所: `/ui#patrol-runs`

受け取る値 (`#patrol-runs?名前=値`): `rule`、`cursor`

必須パーツ:

- `patrol-run-list`: 投稿された物と、見送った訳を見ます。

## 読む

### `patrol.runs`

巡回の走った記録。新しい順で、next_cursor を渡すと続き。段は `read`。使うパーツ: `patrol-run-list`

**C++ の Cc に、まだ口が無い。** 話題を選んで投稿する巡回は AI を使うので、C++ 版の Cc では動かさないと決めている。 想定する口: `GET /v1/rules/runs`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `rule_id` | 文字、64 文字まで | 任意 | `{$state.rule}` |
| `status` | `claimed` `material_selected` `rendering` `rendered` `delivery_pending` `delivered` `delivery_unknown` `skipped` `failed` | 任意 | `{$state.status}` |
| `cursor` | 文字、200 文字まで | 任意 | `{$props.cursor}` |
| `limit` | 整数 | 任意 | `30` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `next_cursor` | 文字 (空あり) | 必ず |
| `runs[].action_kind` | `pick` `event` `reply` `followup` | 必ず |
| `runs[].created_at` | 時刻 (秒) | 必ず |
| `runs[].material.title` | 文字 | 無い時がある |
| `runs[].reason` | 文字 (空あり) | 必ず |
| `runs[].rendered_text` | 文字 (空あり) | 必ず |
| `runs[].rule_id` | 文字 | 必ず |
| `runs[].rule_revision` | 整数 | 必ず |
| `runs[].run_id` | 文字 | 必ず |
| `runs[].status` | `claimed` `material_selected` `rendering` `rendered` `delivery_pending` `delivered` `delivery_unknown` `skipped` `failed` | 必ず |

1 件も無い時: 「走った記録はまだありません。」

## 移る先

`#patrol`、`#patrol-defaults`、`#patrol-run`、`#patrol-runs`、`#rule-log`、`#rule-new`、`#rules`
