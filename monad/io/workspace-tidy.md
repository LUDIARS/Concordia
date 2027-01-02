# 作業フォルダの整理 (`workspace-tidy`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

使い終わった作業フォルダとブランチを片づけます。整理するのは各自の PC の物なので、C++ 版の Cc では動きません。

開く所: `/ui#workspace-tidy`

必須パーツ:

- `workspace-tidy-plan`: 消す前に、何が消えて何が残るかを見ます。
- `workspace-tidy-run`: 安全な物だけを、まとめて片づけます。

## 読む

### `workspace-tidy.preview`

作業フォルダの整理で、何をするか。何も変えない。段は `read`。使うパーツ: `workspace-tidy-plan`

**C++ の Cc に、まだ口が無い。** Cc は個人の PC の物を読まず、動かさない決まりなので、整理は各自の Nexus の側で行う。 想定する口: `GET /v1/admin/ws-cleanup`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `repos[].actions` | 文字の並び | 必ず |
| `repos[].current_branch` | 文字 (空あり) | 必ず |
| `repos[].default_branch` | 文字 (空あり) | 必ず |
| `repos[].deferred` | 文字の並び | 必ず |
| `repos[].error` | 文字 (空あり) | 必ず |
| `repos[].name` | 文字 | 必ず |
| `repos[].path` | 文字 | 必ず |
| `summary` | 組 | 必ず |
| `summary.actions` | 整数 | 必ず |
| `summary.deferred` | 整数 | 必ず |
| `summary.errors` | 整数 | 必ず |
| `summary.repos` | 整数 | 必ず |

1 件も無い時: 「整理する物も、残してある物もありません。」

## 行う

### `workspace-tidy.apply`

作業フォルダの整理のうち、安全な物だけを行う。段は `human`。行う前に確かめる。使うパーツ: `workspace-tidy-run`

**C++ の Cc に、まだ口が無い。** Cc は個人の PC の物を読まず、動かさない決まりなので、整理は各自の Nexus の側で行う。 想定する口: `POST /v1/admin/ws-cleanup`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `repos[].actions` | 文字の並び | 必ず |
| `repos[].current_branch` | 文字 (空あり) | 必ず |
| `repos[].default_branch` | 文字 (空あり) | 必ず |
| `repos[].deferred` | 文字の並び | 必ず |
| `repos[].error` | 文字 (空あり) | 必ず |
| `repos[].name` | 文字 | 必ず |
| `repos[].path` | 文字 | 必ず |
| `summary.actions` | 整数 | 必ず |
| `summary.deferred` | 整数 | 必ず |
| `summary.errors` | 整数 | 必ず |
| `summary.repos` | 整数 | 必ず |
