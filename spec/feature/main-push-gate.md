---
type: feature
title: main 直 push の判定 (no-main-push)
service: concordia
domain:
  - agent-delegation
---

# SPEC-HARNESS-MAIN-PUSH main 直 push の判定

> 所属ドメイン: [`agent-delegation`](../domains/agent-delegation.domain.json)

UX-CC-W4（必要な判断だけを人間へ戻す）を支える。main / master への直接 push は止め続け、
何も送信しないコマンドは止めない。判定は決定的で、シェルを実行しない。

## 1. 判定の対象

対象は「実際に起動される git の push サブコマンド」だけ。`src/harness/shell-commands.ts` が
コマンド列をシェルの区切り (`;` `&&` `||` `|` `&` 改行 `(` `)`) で単純コマンドに分け、
`src/harness/git-push-invocations.ts` が先頭語を見て push の起動を取り出す。

- 先頭語が `git` (パス付き・`.exe` を含む。大文字小文字を問わない) で、`-C <path>` `-c <k=v>` などの
  共通 option を除いたサブコマンドが `push`。
- 先頭に環境変数の代入・`if` `then` `do` などの予約語・`env` `sudo` `timeout` `xargs` などの
  起動用コマンドがあっても同じ。
- データは対象外: ヒアドキュメント本文、引用文字列、パス中の `.git`、ブランチ名やファイル名の語、
  コメント、他のコマンドの引数。
- ただし引用やヒアドキュメントの中でも**シェルが実行するもの**は対象にする: コマンド置換
  (`$(...)`・バッククォート。二重引用内と引用なしヒアドキュメント本文を含む)、プロセス置換、
  `bash -c` / `sh -c` / `eval` / `powershell -Command` / `cmd /c` の引数、シェルの標準入力へ渡す
  ヒアドキュメントと here-string、`-c alias.<name>=...` で定義して同じコマンドで呼ぶ alias。

他の言語の実行系 (node・python など) に渡す本文の中で組み立てる push は判定しない。

## 2. 送り先ブランチ

`src/harness/main-push-detection.ts` が次の順で決める。

| 状況 | main への push とみなす条件 |
|---|---|
| `--all` / `--mirror` / `--branches` | 常に |
| refspec に送り先がある (`origin main`、`HEAD:main`、`x:refs/heads/main`) | 送り先が main / master。`:` (matching) と main に一致するワイルドカードも含む |
| refspec が `HEAD` / `@` だけ | 現在ブランチが main / master |
| refspec が無い (`git push`、`git push origin`) | 現在ブランチが main / master |
| `--tags` だけで refspec が無い | 対象外 (タグだけを送る) |

現在ブランチは、`git -C <path>` があればその checkout の現在ブランチ、無ければ action の `branch`
(cwd の実ブランチ)。`-C` の checkout は `src/harness/push-directory-branches.ts` が
`git branch --show-current` で読み、`HarnessAction.pushDirectoryBranches` に載せる。読む側は
Cc の gate (`src/api/harness-session.ts`) と、Cc が使えないときの `supervisor-cli.ts`。
hook から届いた値は使わず、読む側で解決する。パスが変数を含む・存在しないなどで読めないときは
cwd のブランチで判定する (従来どおりで緩めない)。読んで空 (detached HEAD) なら main ではない。

## 3. 不変条件

- INV-1: 判定の述語は純関数。git の読み取りは action を組み立てる側に置く。
- INV-2: 送り先が main / master の起動と、main の checkout からの ref 省略 push は deny する。
- INV-3: 何も起動しない文字列 (§1 のデータ) だけでは deny しない。
- INV-4: 許可リスト (`harness.main_push_allowlist`) の扱いは変えない。blackbox の特徴量
  `command_pushes_main` は同じ判定を使う。

## 4. 受け入れ条件

`src/harness/main-push-detection.test.ts`: 誤検知の例 (依頼文を書く node ヒアドキュメント、
不具合報告の本文、`push` を含むブランチ名の worktree 作成) が allow、ref 省略で main・
`origin main`・`HEAD:main`・`--all`・`--mirror`・main の checkout を指す `git -C` が deny。
`src/api/harness-session-main-push.test.ts`: gate の実経路で同じ判定になる。
