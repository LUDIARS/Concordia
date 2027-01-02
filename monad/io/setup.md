# 初めの設定 (`setup`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

AI の道具を Cc につなぐ時に、1 回だけ行います。

開く所: `/ui#setup`。Cc の画面でだけ開ける

必須パーツ:

- `setup-guide`: 何を、どこに入れるかを見ます。
- `setup-powershell`: Windows で文字が壊れるのを防ぎます。

## 読む

### `setup.guide`

AI の道具に入れる、スキルと設定の中身。段は `read`。使うパーツ: `setup-guide`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `provider` | `claude-code` `gemini-cli` `codex-cli` | 任意 | `{$state.provider}` |
| `repo_path` | 文字、1000 文字まで | 任意 | `{$state.repo}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `hook_settings_target` | 文字 | 必ず |
| `hook_support` | `requires-client-hook-support` `unsupported` | 必ず |
| `install.settings_merge` | 組 | 必ず |
| `install.skills[].content` | 文字 | 必ず |
| `install.skills[].name` | 文字 | 必ず |
| `install.skills[].target_path` | 文字 | 必ず |
| `install.skills[].version` | 整数 | 必ず |
| `instructions` | 文字 | 必ず |
| `placement` | `user-level` `per-repo` | 必ず |
| `skill_version` | 文字 | 必ず |
| `url` | 文字 | 必ず |

1 件も無い時: 「配っているスキルはありません。」

断り:

- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

### `projects.list`

プロジェクトのコードの一覧。段は `read`。使うパーツ: `project-short-names`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `project_codes[].code` | 文字 | 必ず |
| `project_codes[].project` | 文字 | 必ず |

1 件も無い時: 「登録したプロジェクトはありません。」

断り:

- `project_codes_unavailable`: この Cc では、プロジェクトの登録簿を読めません。

## 移る先

`/projects`
