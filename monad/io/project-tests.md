# 審査のテスト (`project-tests`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

審査のたびに、リポジトリの写しで回します。

開く所: `/ui#project-tests`。Cc の画面でだけ開ける

受け取る値 (`#project-tests?名前=値`): `code`

必須パーツ:

- `project-test-list`: 審査で必ず回すテストを見ます。
- `project-test-add`: 審査で回すテストを足します。

## 読む

### `projects.review-tests`

審査で回すテストの一覧。段は `read`。使うパーツ: `project-test-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `code` | 文字、64 文字まで | 必須 | `{$props.code}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `test_cases[].always` | 真偽 | 必ず |
| `test_cases[].args` | 文字の並び | 必ず |
| `test_cases[].command` | 文字 | 必ず |
| `test_cases[].cwd` | 文字 | 必ず |
| `test_cases[].kinds` | 文字の並び (空あり) | 必ず |
| `test_cases[].name` | 文字 | 必ず |
| `test_cases[].runtime` | 真偽 | 必ず |
| `test_cases[].timeout_ms` | 数 | 必ず |

1 件も無い時: 「登録したテストはありません。」

断り:

- `project_code_not_found`: このプロジェクトは登録されていません。
- `revisor_unavailable`: この Cc には、審査の Revisor が設定されていません。
- `revisor_unreachable`: 審査の Revisor につながりません。
- `revisor_not_registered`: Revisor に、このリポジトリの登録がありません。

## 行う

### `projects.remove-review-test`

審査で回すテストを消す。段は `human`。行う前に確かめる。使うパーツ: `project-test-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `code` | 文字、64 文字まで | 必須 | `{$props.code}` |
| `name` | 文字、100 文字まで | 必須 | `{name}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `project_codes_write_disabled`: この Cc では、プロジェクトの登録を画面から変えられません。設定で切ってあります。
- `project_code_not_found`: このプロジェクトは登録されていません。
- `revisor_unavailable`: この Cc には、審査の Revisor が設定されていません。
- `revisor_unreachable`: 審査の Revisor につながりません。
- `revisor_not_registered`: Revisor に、このリポジトリの登録がありません。
- `revisor_test_case_not_found`: そのテストはもうありません。
- `revisor_test_case_last`: 最後の 1 件は消せません。
- `revisor_test_cases_update_failed`: Revisor が変更を受け付けませんでした。命令の文字を確かめてください。

### `projects.add-review-test`

審査で回すテストを足す。段は `human`。行う前に確かめる。使うパーツ: `project-test-add`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `name` | 文字、100 文字まで | 必須 | 入力欄「名前」 |
| `command` | 文字、260 文字まで | 必須 | 入力欄「コマンド」 |
| `cwd` | 文字、1000 文字まで | 任意 | 入力欄「場所」 |
| `timeout_ms` | 整数、1000 から 3600000 | 任意 | 入力欄「上限 (ミリ秒)」 |
| `code` | 文字、64 文字まで | 必須 | `{$props.code}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `project_codes_write_disabled`: この Cc では、プロジェクトの登録を画面から変えられません。設定で切ってあります。
- `invalid_revisor_test_case`: 入れた中身の形が違います。使えない文字は " & | < > ^ % ! です。
- `project_code_not_found`: このプロジェクトは登録されていません。
- `revisor_unavailable`: この Cc には、審査の Revisor が設定されていません。
- `revisor_unreachable`: 審査の Revisor につながりません。
- `revisor_not_registered`: Revisor に、このリポジトリの登録がありません。
- `revisor_test_case_exists`: 同じ名前のテストがもうあります。
- `revisor_test_case_limit`: テストは 32 件までです。
- `revisor_test_cases_update_failed`: Revisor が変更を受け付けませんでした。命令の文字を確かめてください。

## 移る先

`#project`、`#project-notices`、`#projects`、`/projects`
