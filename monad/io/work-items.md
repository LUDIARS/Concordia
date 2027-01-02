# 作業の一覧 (`work-items`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

自分の作業は題まで、組織全体は件数だけを見ます。

開く所: `/ui#work-items`

必須パーツ:

- `my-work`: 自分の拠点で何が止まっているかを見ます。
- `org-work`: どのプロジェクトに作業がたまっているかを見ます。

## 読む

### `work.list`

作業の一覧。mine は自分の分、org は組織全体の件数と状態。段は `read`。使うパーツ: `my-work`、`org-work`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `scope` | `mine` `org` | 任意 | `mine`、`org` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `details` | 真偽 | 無い時がある |
| `items[].projectKey` | 文字 (空あり) | 無い時がある |
| `items[].reportedState` | `active` `waiting` `blocked` `done` `stopped` `unknown` | 無い時がある |
| `items[].runId` | 文字 (空あり) | 無い時がある |
| `items[].siteId` | 文字 | 無い時がある |
| `items[].startedAt` | ISO 8601 の時刻 (空あり) | 無い時がある |
| `items[].state` | `active` `waiting` `blocked` `done` `stopped` `unknown` | 無い時がある |
| `items[].title` | 文字 | 無い時がある |
| `items[].updatedAt` | ISO 8601 の時刻 | 無い時がある |
| `items[].workId` | 文字 | 無い時がある |
| `projects[].items[].siteName` | 文字 | 無い時がある |
| `projects[].items[].state` | `active` `waiting` `blocked` `done` `stopped` `unknown` | 無い時がある |
| `projects[].items[].title` | 文字 | 無い時がある |
| `projects[].items[].updatedAt` | ISO 8601 の時刻 | 無い時がある |
| `projects[].projectKey` | 文字 (空あり) | 無い時がある |
| `projects[].states.active` | 整数 | 無い時がある |
| `projects[].states.blocked` | 整数 | 無い時がある |
| `projects[].states.done` | 整数 | 無い時がある |
| `projects[].states.stopped` | 整数 | 無い時がある |
| `projects[].states.unknown` | 整数 | 無い時がある |
| `projects[].states.waiting` | 整数 | 無い時がある |
| `projects[].total` | 整数 | 無い時がある |

1 件も無い時: 「自分の作業はありません。自分の Nexus がまだ報告していない時も、ここは空です。」、「報告された作業はまだありません。」、「ありません。」

断り:

- `nexus_work_unavailable`: この Cc では、作業の報告を受けていません。

## 移る先

`#chat`
