# 確認チェックシート (`checksheet`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

朝の棚卸しが見つけた、人の確認を待つタスクです。

開く所: `/ui#checksheet`。Cc の画面でだけ開ける

受け取る値 (`#checksheet?名前=値`): `date`、`project`

必須パーツ:

- `checksheet-day`: その日に人が確かめる物が、どのプロジェクトにあるかを見ます。
- `checksheet-items`: 動いたかどうかを人が確かめて、結果を残します。

## 読む

### `checksheet.get`

確認チェックシートの 1 日分 (プロジェクトごとの件数)段は `read`。使うパーツ: `checksheet-day`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `date` | 文字、10 文字まで | 任意 | `{$props.date}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `sheet` | 組 (空あり) | 必ず |
| `sheet.date` | 文字 | 無い時がある |
| `sheet.discoveryFailed` | 真偽 | 無い時がある |
| `sheet.projects[].error` | 文字 (空あり) | 無い時がある |
| `sheet.projects[].id` | 整数 | 無い時がある |
| `sheet.projects[].total` | 整数 | 無い時がある |
| `sheet.status` | `ready` `scanning` `interrupted` | 無い時がある |

1 件も無い時: 「確かめる物はありません。」

### `checksheet.items`

確認チェックシートの項目。25 件ずつで、page は 0 から。段は `read`。使うパーツ: `checksheet-items`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `date` | 文字、10 文字まで | 必須 | `{$props.date}` |
| `project` | 文字、16 文字まで | 必須 | `{$props.project}` |
| `page` | 文字、15 文字まで | 任意 | `{$state.page}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `items[].note` | 文字 (空あり) | 必ず |
| `items[].outcome` | `queued` `done` `problem` `changed` `unknown` (空あり) | 必ず |
| `items[].prs` | 文字の並び | 必ず |
| `items[].prs[]` | 文字 | 必ず |
| `items[].revision` | 文字 | 必ず |
| `items[].taskId` | 文字 | 必ず |
| `items[].title` | 文字 | 必ず |

1 件も無い時: 「この頁に、確かめる物はありません。」

## 行う

### `checksheet.submit`

確認の結果を送る。selections は [{taskId, revision, action, note}]。段は `human`。行う前に確かめる。使うパーツ: `checksheet-items`、`checksheet-problem`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `date` | 文字、10 文字まで | 必須 | `{$props.date}` |
| `project` | 文字、16 文字まで | 必須 | `{$props.project}` |
| `selections` | 形の決まらない値 | 必須 | `[{"taskId":"{taskId}","revision":"{revision}","action":"confirmed","note":""}]`、`[{"taskId":"{$props.item.taskId}","revision":"{$props.item.revision}","action":"problem","note":"{$state.note}"}]` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `accepted` | 整数 | 必ず |

## 移る先

`#checksheet`
