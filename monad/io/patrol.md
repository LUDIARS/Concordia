# 巡回の素材と知識 (`patrol`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

巡回が話題を選ぶ元です。C++ 版の Cc は巡回を動かさないので、ここは動きません。

開く所: `/ui#patrol`。Cc の画面でだけ開ける

必須パーツ:

- `patrol-sources`: 投稿されない時に、素材が取れているかを見ます。
- `patrol-knowledge`: 文の元になる知識が新しいかを見ます。

## 読む

### `patrol.sources`

巡回の素材を取る所と、使えるか。段は `read`。使うパーツ: `patrol-sources`

**C++ の Cc に、まだ口が無い。** 話題を選んで投稿する巡回は AI を使うので、C++ 版の Cc では動かさないと決めている。 想定する口: `GET /v1/rules/sources`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `sources[].label` | 文字 | 必ず |
| `sources[].lastError` | 文字 (空あり) | 必ず |
| `sources[].lastFetchedAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `sources[].reason` | 文字 (空あり) | 必ず |
| `sources[].sourceId` | 文字 | 必ず |
| `sources[].status` | `ready` `unavailable` | 必ず |

1 件も無い時: 「素材を取る所はありません。」

### `patrol.knowledge`

巡回が使う知識の取り込みの様子。段は `read`。使うパーツ: `patrol-knowledge`

**C++ の Cc に、まだ口が無い。** 話題を選んで投稿する巡回は AI を使うので、C++ 版の Cc では動かさないと決めている。 想定する口: `GET /v1/rules/knowledge`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `notion_roots` | 並び | 無い時がある |
| `notion_roots[].excluded` | 整数 | 無い時がある |
| `notion_roots[].has_summary` | 真偽 | 無い時がある |
| `notion_roots[].last_error` | 文字 (空あり) | 無い時がある |
| `notion_roots[].last_success_at` | 時刻 (秒) (空あり) | 無い時がある |
| `notion_roots[].pages` | 整数 | 無い時がある |
| `notion_roots[].pending_analyses` | 整数 | 無い時がある |
| `notion_roots[].root_id` | 文字 | 無い時がある |
| `notion_roots[].title` | 文字 (空あり) | 無い時がある |
| `sources[].configured` | 真偽 | 必ず |
| `sources[].counts[].chunks` | 整数 | 必ず |
| `sources[].counts[].doc_type` | 文字 | 必ず |
| `sources[].counts[].docs` | 整数 | 必ず |
| `sources[].counts[].scope` | `hq` `public` | 必ず |
| `sources[].kind` | `ludiars` `revisor` `notion` | 必ず |
| `sources[].last_error` | 文字 (空あり) | 必ず |
| `sources[].last_success_at` | 時刻 (秒) (空あり) | 必ず |
| `sources[].running` | 真偽 | 必ず |

1 件も無い時: 「知識を取る所はありません。」、「まだ 1 件もありません。」

断り:

- `knowledge_unavailable`: この Cc では、知識の取り込みを動かしていません。

## 行う

### `patrol.refresh-knowledge`

巡回が使う知識を取り直す。kinds を省くと全部。段は `human`。使うパーツ: `patrol-knowledge`

**C++ の Cc に、まだ口が無い。** 話題を選んで投稿する巡回は AI を使うので、C++ 版の Cc では動かさないと決めている。 想定する口: `POST /v1/rules/knowledge/refresh`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `kinds` | `ludiars` `revisor` `notion`の並び | 任意 | `["{kind}"]` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `knowledge_unavailable`: この Cc では、知識の取り込みを動かしていません。

## 移る先

`#patrol`、`#patrol-defaults`、`#patrol-runs`、`#rule-log`、`#rule-new`、`#rules`
