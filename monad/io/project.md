# プロジェクト 1 件の設定 (`project`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#project`。Cc の画面でだけ開ける

受け取る値 (`#project?名前=値`): `code`

必須パーツ:

- `project-editor`: 1 つのプロジェクトの設定を、まとまりごとに直します。
- `project-base`: 略称・名前・場所を直します。
- `project-duties`: 作業の時に必ず行う事を決めます。
- `project-review-flow`: 審査のやり方と、Issue の流れを決めます。
- `project-owners`: 担当するチームと子会社を決めます。

## 読む

### `projects.settings`

プロジェクトごとの設定・所属・審査の登録と、選べるチームと子会社。段は `read`。使うパーツ: `project-editor`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `entries[].code` | 文字 | 必ず |
| `entries[].conflux_flow` | 真偽 | 必ず |
| `entries[].contract_enabled` | 真偽 | 必ず |
| `entries[].ddd_enabled` | 真偽 | 必ず |
| `entries[].domain_review` | 真偽 | 必ず |
| `entries[].github_issue_workflow` | 真偽 | 必ず |
| `entries[].ontime_tests_required` | 真偽 | 必ず |
| `entries[].project` | 文字 | 必ず |
| `entries[].public_issues` | 真偽 | 必ず |
| `entries[].renamed_from` | 文字の並び | 必ず |
| `entries[].repo_origin` | 文字 (空あり) | 必ず |
| `entries[].repo_path` | 文字 | 必ず |
| `entries[].revisor.registered` | 真偽 | 無い時がある |
| `entries[].revisor.workflow` | 文字 (空あり) | 無い時がある |
| `entries[].revisor_workflow` | 文字 (空あり) | 必ず |
| `entries[].subsidiaries[].id` | 文字 | 必ず |
| `entries[].subsidiaries[].name` | 文字 | 必ず |
| `entries[].teams[].id` | 文字 | 必ず |
| `entries[].teams[].name` | 文字 | 必ず |
| `entries[].tests_required` | 真偽 | 必ず |
| `entries[].updated_at` | 時刻 (ミリ秒) | 必ず |
| `revisor_available` | 真偽 | 必ず |
| `subsidiaries` | 並び | 必ず |
| `subsidiaries[].id` | 文字 | 必ず |
| `subsidiaries[].name` | 文字 | 必ず |
| `teams` | 並び | 必ず |
| `teams[].id` | 文字 | 必ず |
| `teams[].name` | 文字 | 必ず |

1 件も無い時: 「このプロジェクトは見つかりません。」、「どのチームの物でもありません。」、「本社だけの物です。」

断り:

- `project_codes_unavailable`: この Cc では、プロジェクトの登録簿を読めません。
- `project_codes_unreadable`: プロジェクトの登録簿が壊れていて読めません。

## 行う

### `projects.update`

プロジェクトの登録・審査の決まり・知らせの先を変える。段は `human`。使うパーツ: `project-base`、`project-duties`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `code` | 文字、32 文字まで | 任意 | 入力欄「略称」 |
| `project` | 文字、64 文字まで | 任意 | 入力欄「名前」 |
| `repo_path` | 文字、1000 文字まで | 任意 | 入力欄「リポジトリの場所」 |
| `repo_origin` | 文字 (空あり)、1000 文字まで | 任意 | 入力欄「GitHub の場所」 |
| `target` | 文字、64 文字まで | 必須 | `{$props.entry.code}` |
| `domain_review` | 真偽 | 任意 | 入力欄「ドメインの情報を Discord へ出す」 |
| `ddd_enabled` | 真偽 | 任意 | 入力欄「ドメインの定義を必ず書く」 |
| `contract_enabled` | 真偽 | 任意 | 入力欄「作業の契約を使う」 |
| `tests_required` | 真偽 | 任意 | 入力欄「テストを必ず書く」 |
| `ontime_tests_required` | 真偽 | 任意 | 入力欄「作業しながらのテストを必ず行う」 |
| `conflux_flow` | 真偽 | 任意 | 入力欄「Conflux の流れを使う」 |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `project_code.code` | 文字 | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `project_codes_write_disabled`: この Cc では、プロジェクトの登録を画面から変えられません。設定で切ってあります。
- `invalid_project_code`: 入れた中身の形が違います。略称は英字で始まる 32 文字まで、GitHub の URL は https://github.com/ から始まる物だけです。
- `project_code_not_found`: このプロジェクトは登録されていません。
- `project_code_conflict`: 同じ略称・名前・フォルダ・URL のどれかが、もう登録されています。
- `repository_outside_workspace`: そのフォルダは、Cc が扱ってよい場所の外にあります。
- `invalid_git_repository`: そのフォルダは git のリポジトリではありません。
- `subsidiary_not_found`: 子会社が見つかりません。

### `projects.remove`

プロジェクトの登録を消す。段は `human`。行う前に確かめる。使うパーツ: `project-base`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `code` | 文字、64 文字まで | 必須 | `{$props.entry.code}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `project_codes_write_disabled`: この Cc では、プロジェクトの登録を画面から変えられません。設定で切ってあります。
- `project_code_not_found`: このプロジェクトは登録されていません。

### `projects.set-review-mode`

審査とリリースの進め方を変える。段は `human`。行う前に確かめる。使うパーツ: `project-review-flow`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `code` | 文字、64 文字まで | 必須 | `{$props.entry.code}` |
| `workflow` | `revisor` `github` | 必須 | `revisor`、`github` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `project_codes_write_disabled`: この Cc では、プロジェクトの登録を画面から変えられません。設定で切ってあります。
- `project_code_not_found`: このプロジェクトは登録されていません。
- `revisor_unavailable`: この Cc には、審査の Revisor が設定されていません。
- `revisor_unreachable`: 審査の Revisor につながりません。
- `revisor_not_registered`: Revisor に、このリポジトリの登録がありません。
- `revisor_workflow_update_failed`: Revisor が変更を受け付けませんでした。

### `projects.set-issue-flow`

GitHub の Issue から作業を始めるかを変える。段は `human`。行う前に確かめる。使うパーツ: `project-review-flow`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `code` | 文字、64 文字まで | 必須 | `{$props.entry.code}` |
| `enabled` | 真偽 | 必須 | `true`、`false` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `project_codes_write_disabled`: この Cc では、プロジェクトの登録を画面から変えられません。設定で切ってあります。
- `project_code_not_found`: このプロジェクトは登録されていません。
- `repo_origin_required`: GitHub の URL が無いので、Issue を読めません。

### `projects.set-public-issues`

採用したバグ報告を、だれでも見える所に出すかを変える。段は `human`。行う前に確かめる。使うパーツ: `project-review-flow`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `code` | 文字、64 文字まで | 必須 | `{$props.entry.code}` |
| `enabled` | 真偽 | 必須 | `true`、`false` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `project_codes_write_disabled`: この Cc では、プロジェクトの登録を画面から変えられません。設定で切ってあります。
- `project_code_not_found`: このプロジェクトは登録されていません。

### `projects.set-teams`

プロジェクトを持つチームを入れ替える。段は `human`。行う前に確かめる。使うパーツ: `project-owners`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `team_ids` | 文字の並び | 必須 | 入力欄「チーム」 |
| `code` | 文字、64 文字まで | 必須 | `{$props.entry.code}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `project_codes_write_disabled`: この Cc では、プロジェクトの登録を画面から変えられません。設定で切ってあります。
- `project_code_not_found`: このプロジェクトは登録されていません。
- `repo_origin_required_for_team`: チームを付けるには、先に GitHub の URL が要ります。
- `team_not_found`: チームが見つかりません。

### `projects.set-subsidiaries`

プロジェクトの関係会社を入れ替える。段は `human`。行う前に確かめる。使うパーツ: `project-owners`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `subsidiary_ids` | 文字の並び | 必須 | 入力欄「子会社」 |
| `code` | 文字、64 文字まで | 必須 | `{$props.entry.code}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `project_codes_write_disabled`: この Cc では、プロジェクトの登録を画面から変えられません。設定で切ってあります。
- `project_code_not_found`: このプロジェクトは登録されていません。
- `subsidiary_not_found`: 子会社が見つかりません。

## 移る先

`#project`、`#project-notices`、`#project-tests`、`#projects`、`/projects`
