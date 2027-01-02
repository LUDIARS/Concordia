# 絵文字とスキル (`settings-reaction-skills`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#settings-reaction-skills`。Cc の画面でだけ開ける

必須パーツ:

- `reaction-skill-list`: どの絵文字で、どのスキルが始まるかを見ます。
- `reaction-skill-add`: 使うスキルを割り当てます。
- `reaction-skill-setup`: 初めの割り当てをまとめて入れます。

## 読む

### `reactions.skills`

絵文字とスキルの割り当て、初めの割り当て、選べるスキル。段は `read`。使うパーツ: `reaction-skill-add`、`reaction-skill-list`、`reaction-skill-setup`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `entries[].action` | 文字 | 無い時がある |
| `entries[].args` | 文字 | 無い時がある |
| `entries[].cwd` | 文字 | 無い時がある |
| `entries[].emoji` | 文字 | 必ず |
| `entries[].label` | 文字 | 無い時がある |
| `entries[].mode` | `inject` `headless` | 必ず |
| `entries[].model` | 文字 | 無い時がある |
| `entries[].skill` | 文字 | 必ず |
| `notes` | 文字の並び | 必ず |
| `notes[]` | 文字 | 必ず |
| `presets[].available` | 真偽 | 必ず |
| `presets[].emoji` | 文字 | 必ず |
| `presets[].label` | 文字 | 無い時がある |
| `presets[].skill` | 文字 | 必ず |
| `skills` | 並び | 必ず |
| `skills[].description` | 文字 | 必ず |
| `skills[].name` | 文字 | 必ず |

1 件も無い時: 「割り当てはまだありません。」

断り:

- `workflow_disabled`: この Cc では、この機能を切っています。

### `reactions.policies`

動きごとの、子会社で使えるかと、要る権限。段は `read`。使うパーツ: `reaction-skill-add`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `actions` | 並び | 必ず |
| `actions[].action` | 文字 | 必ず |
| `actions[].help.label` | 文字 | 必ず |

断り:

- `workflow_disabled`: この Cc では、この機能を切っています。

## 行う

### `reactions.unassign-skill`

スキルの割り当てを外す。段は `human`。行う前に確かめる。使うパーツ: `reaction-skill-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `emoji` | 文字、32 文字まで | 必須 | `{emoji}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `reactions_disabled`: この Cc では、リアクションの設定の書き込みを開いていません。

### `reactions.assign-skill`

絵文字にスキルを割り当てる。段は `human`。行う前に確かめる。使うパーツ: `reaction-skill-add`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `emoji` | 文字、32 文字まで | 必須 | 入力欄「絵文字」 |
| `skill` | 文字、64 文字まで | 必須 | 入力欄「スキル」 |
| `mode` | `inject` `headless` | 必須 | 入力欄「渡し方」 |
| `args` | 文字、200 文字まで | 任意 | 入力欄「引数」 |
| `model` | 文字、64 文字まで | 任意 | 入力欄「モデル」 |
| `cwd` | 文字、400 文字まで | 任意 | 入力欄「動かす場所」 |
| `action` | 文字、64 文字まで | 任意 | 入力欄「権限を確かめる動き」 |
| `label` | 文字、80 文字まで | 任意 | 入力欄「見せる名前」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `reactions_disabled`: この Cc では、リアクションの設定の書き込みを開いていません。

### `reactions.add-presets`

初めの割り当てのうち、まだ無い物を足す。段は `human`。行う前に確かめる。使うパーツ: `reaction-skill-setup`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `missing_skills` | 文字の並び | 必ず |

断り:

- `reactions_disabled`: この Cc では、リアクションの設定の書き込みを開いていません。

### `reactions.migrate`

組み込みの割り当てを、スキルの割り当てに書き出す。段は `human`。行う前に確かめる。使うパーツ: `reaction-skill-setup`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `added` | 文字の並び | 必ず |
| `migrated` | 整数 | 必ず |
| `uncovered` | 文字の並び | 必ず |

断り:

- `reactions_disabled`: この Cc では、リアクションの設定の書き込みを開いていません。

### `reactions.rescan-skills`

選べるスキルの一覧を読み直す。段は `human`。使うパーツ: `reaction-skill-setup`

渡す物は無い。

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。

## 移る先

`#settings`、`#settings-reaction-emoji`、`#settings-reaction-skills`、`#settings-reactions`
