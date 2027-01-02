# 辞書を直す提案 1 件 (`dictionary-change`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#dictionary-change`

受け取る値 (`#dictionary-change?名前=値`): `id`

必須パーツ:

- `change-review`: 今の辞書との差を読んで、採用するか断るかを決めます。

## 読む

### `changes.get`

提案の中身と、今の辞書との差分。段は `read`。使うパーツ: `change-review`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `proposal.baseVersion` | 文字 (空あり) | 必ず |
| `proposal.blockedBy` | `dictionary_kind_unavailable` `base_version_outdated` (空あり) | 必ず |
| `proposal.content` | 文字 | 必ず |
| `proposal.currentVersion` | 文字 (空あり) | 必ず |
| `proposal.decidedAt` | ISO 8601 の時刻 (空あり) | 必ず |
| `proposal.decidedBy` | 文字 (空あり) | 必ず |
| `proposal.diff.added` | 整数 | 無い時がある |
| `proposal.diff.coarse` | 真偽 | 無い時がある |
| `proposal.diff.lines` | 並び | 無い時がある |
| `proposal.diff.lines[].op` | `same` `add` `remove` | 無い時がある |
| `proposal.diff.lines[].text` | 文字 | 無い時がある |
| `proposal.diff.removed` | 整数 | 無い時がある |
| `proposal.key` | 文字 | 必ず |
| `proposal.kind` | `skill` `memory` `rule` `inject` | 必ず |
| `proposal.note` | 文字 (空あり) | 必ず |
| `proposal.proposedAt` | ISO 8601 の時刻 | 必ず |
| `proposal.reason` | 文字 | 必ず |
| `proposal.siteId` | 文字 | 必ず |
| `proposal.state` | `pending` `accepted` `rejected` | 必ず |

断り:

- `nexus_proposals_unavailable`: この Cc では、辞書を直す提案を使えません。
- `proposal_not_found`: この提案は見られません。

## 行う

### `changes.accept`

提案を採用する。段は `human`。行う前に確かめる。使うパーツ: `change-review`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `note` | 文字、2000 文字まで | 任意 | 入力欄「ひとこと」 |
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |
| `actor` | 文字、100 文字まで | 必須 | `Cc の画面から` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `nexus_proposals_disabled`: この Cc では、辞書を直す提案を切っています。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `proposal_not_found`: この提案は見られません。
- `proposal_already_decided`: この提案は、もう決まっています。
- `base_version_outdated`: 元にした版が今の辞書と違うので、採用できません。出した人に、今の版から作り直してもらってください。
- `dictionary_kind_unavailable`: この種類は、まだ辞書に入れられません。
- `owner_consent_required`: 本人の承諾が無いので、採用できません。
- `dictionary_refused`: 辞書が受け付けませんでした。

### `changes.reject`

提案を却下する。段は `human`。行う前に確かめる。使うパーツ: `change-review`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `reason` | 文字、2000 文字まで | 必須 | 入力欄「断る訳」 |
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |
| `actor` | 文字、100 文字まで | 必須 | `Cc の画面から` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `nexus_proposals_disabled`: この Cc では、辞書を直す提案を切っています。
- `proposal_not_found`: この提案は見られません。
- `proposal_already_decided`: この提案は、もう決まっています。

## 移る先

`#dictionary`、`#dictionary-changes`
