# プロジェクトの登録 (`projects`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

プロジェクトの略称と、対応するリポジトリの元の記録です。

開く所: `/ui#projects`。Cc の画面でだけ開ける

必須パーツ:

- `project-list`: 略称と、対応する場所を引きます。
- `project-register`: 新しいプロジェクトを登録します。

## 読む

### `projects.settings`

プロジェクトごとの設定・所属・審査の登録と、選べるチームと子会社。段は `read`。使うパーツ: `project-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `entries[].code` | 文字 | 必ず |
| `entries[].github_issue_workflow` | 真偽 | 必ず |
| `entries[].project` | 文字 | 必ず |
| `entries[].public_issues` | 真偽 | 必ず |
| `entries[].repo_origin` | 文字 (空あり) | 必ず |
| `entries[].repo_path` | 文字 | 必ず |
| `entries[].revisor.registered` | 真偽 | 無い時がある |
| `entries[].subsidiaries` | 並び | 必ず |
| `entries[].teams` | 並び | 必ず |
| `revisor_available` | 真偽 | 必ず |

1 件も無い時: 「当たるプロジェクトはありません。」

断り:

- `project_codes_unavailable`: この Cc では、プロジェクトの登録簿を読めません。
- `project_codes_unreadable`: プロジェクトの登録簿が壊れていて読めません。

## 行う

### `projects.register`

プロジェクトのコードを登録する。段は `human`。使うパーツ: `project-register`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `code` | 文字、32 文字まで | 必須 | 入力欄「略称」 |
| `repo_path` | 文字、1000 文字まで | 必須 | 入力欄「リポジトリの場所」 |
| `project` | 文字、64 文字まで | 任意 | 入力欄「名前」 |
| `repo_origin` | 文字、1000 文字まで | 任意 | 入力欄「GitHub の場所」 |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `project_code.code` | 文字 | 必ず |

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `project_codes_write_disabled`: この Cc では、プロジェクトの登録を画面から変えられません。設定で切ってあります。
- `invalid_project_code`: 入れた中身の形が違います。略称は英字で始まる 32 文字まで、GitHub の URL は https://github.com/ から始まる物だけです。
- `project_code_conflict`: 同じ略称・名前・フォルダ・URL のどれかが、もう登録されています。
- `repository_outside_workspace`: そのフォルダは、Cc が扱ってよい場所の外にあります。
- `invalid_git_repository`: そのフォルダは git のリポジトリではありません。

## 移る先

`#project`、`/projects`
