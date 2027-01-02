# 審査と子の様子 (`operation-board`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

離れた機械から届いた様子です。全部のプロジェクトを運営する人だけが見られます。

開く所: `/ui#operation-board`。Cc の画面でだけ開ける

必須パーツ:

- `review-board`: 離れた機械の審査で、人の手が要る物を見つけます。
- `worker-board`: どの子が、どの AI を使えるかを見ます。

## 読む

### `ana.board`

離れた機械から届いた、審査と子の様子。段は `read`。使うパーツ: `review-board`、`worker-board`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `at` | ISO 8601 の時刻 | 必ず |
| `mirror` | 並び (空あり) | 必ず |
| `mirror[].clockAhead` | 真偽 | 必ず |
| `mirror[].collection` | `current` `syncing` `stale` `conflict` | 必ず |
| `mirror[].observedAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `mirror[].source` | 文字 | 必ず |
| `mirror[].unreadable` | 整数 | 必ず |
| `mirror[].workerId` | 文字 | 必ず |
| `reviews[].advisoryCount` | 整数 | 必ず |
| `reviews[].base` | 文字 (空あり) | 必ず |
| `reviews[].basisKnown` | 真偽 | 必ず |
| `reviews[].changed` | 文字の並び | 必ず |
| `reviews[].collection` | `current` `syncing` `stale` `conflict` | 必ず |
| `reviews[].evidence` | `current` `unsure` `previous` | 必ず |
| `reviews[].forecast.score` | 文字 (空あり) | 必ず |
| `reviews[].forecast.threshold` | 文字 (空あり) | 必ず |
| `reviews[].head` | 文字 (空あり) | 必ず |
| `reviews[].id` | 文字 | 必ず |
| `reviews[].number` | 整数 | 必ず |
| `reviews[].observedAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `reviews[].reasonCount` | 整数 | 必ず |
| `reviews[].repository` | 文字 | 必ず |
| `reviews[].reviewedHead` | 文字 (空あり) | 必ず |
| `reviews[].tests[].durationMs` | 整数 (空あり) | 必ず |
| `reviews[].tests[].name` | 文字 | 必ず |
| `reviews[].tests[].state` | `passed` `failed` `unrun` `error` `running` `unknown` | 必ず |
| `reviews[].title` | 文字 (空あり) | 必ず |
| `reviews[].verdict` | `merged` `closed` `reviewing` `version_changed` `test_failed` `returned` `review_stopped` `unverified` `score_over` `waiting_acceptance` | 必ず |
| `reviews[].workerId` | 文字 | 必ず |
| `workers[].capabilities[].available` | 真偽 | 必ず |
| `workers[].capabilities[].collection` | `current` `syncing` `stale` `conflict` | 必ず |
| `workers[].capabilities[].expiresAt` | ISO 8601 の時刻 | 必ず |
| `workers[].capabilities[].model` | 文字 | 必ず |
| `workers[].capabilities[].provider` | 文字 | 必ず |
| `workers[].capabilities[].reason` | 文字 (空あり) | 必ず |
| `workers[].capabilities[].version` | 文字 (空あり) | 必ず |
| `workers[].collection` | `current` `syncing` `stale` `conflict` | 必ず |
| `workers[].observedAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `workers[].state` | 組 (空あり) | 必ず |
| `workers[].state.assignments` | 整数 | 無い時がある |
| `workers[].state.keptResults` | 整数 | 無い時がある |
| `workers[].state.route` | 文字 | 無い時がある |
| `workers[].workerId` | 文字 | 必ず |

1 件も無い時: 「審査の様子は、まだ届いていません。」、「子の様子は、まだ届いていません。」、「開いている PR は届いていません。」、「検査の記録がありません。通ったとは言えません。」、「ありません。」、「使える AI の届けがありません。」

断り:

- `forbidden`: これを見る、または行う役割がありません。

### `ana.services`

運営エンジンが頼める相手と、その機能。段は `read`。使うパーツ: `operation-services`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `services[].actions[].allowed` | 真偽 | 無い時がある |
| `services[].actions[].needsApproval` | 真偽 | 無い時がある |
| `services[].actions[].needsPerson` | 真偽 | 無い時がある |
| `services[].actions[].subject` | 文字 | 無い時がある |
| `services[].actions[].summary` | 文字 | 無い時がある |
| `services[].actions[].version` | 文字 | 無い時がある |
| `services[].actions[].writes` | 真偽 | 無い時がある |
| `services[].allowedProjects` | 文字の並び | 必ず |
| `services[].approvedWrites` | 真偽 | 必ず |
| `services[].note` | 文字 | 無い時がある |
| `services[].problem` | 文字 | 無い時がある |
| `services[].ready` | 真偽 | 必ず |
| `services[].service` | 文字 | 必ず |
| `services[].summary` | 文字 | 無い時がある |

1 件も無い時: 「登録した相手はありません。」、「許している機能はありません。」

## 移る先

`#operations`
