---
type: feature
title: "PowerShell 実行 — 与えられたテキストを Windows PowerShell で実行する"
description: "本社の Discord から、人の操作 (スラッシュコマンドか 👈 🙏 のリアクション) で与えられたテキストを Windows PowerShell 5.1 で実行し、結果を返信する。実行前に機密情報を受け取る・取り出す系を止め、出力の秘密らしい値を伏せ、全ての要求を監査ログに残す。"
service: concordia
domain: powershell-runner
tags:
  - discord
  - windows
  - audit
status: implemented
related:
  - reaction-workflow.md
  - staff-roster.md
updated: 2026-12-01
---

# PowerShell 実行

> 所属ドメイン: [`powershell-runner`](../domains/powershell-runner.domain.json)

neco 指示 (2026-12-01): 「Cc に『与えられたテキストを Windows PowerShell で実行する』ツールを用意する。
Discord コマンドまたは Discord のリアクションワークフローでも起動する。👈 と 🙏。すでに設定されてたら
上書きで。実行したらリザルトをスレッドで返信で返す。コマンドログは監視し、機密情報を受け取る系はブロックする。」

この機能は Cc 本体と同じユーザ権限で任意のコマンドを動かす。下の検査は**取りこぼしを減らす関門**であって
OS の隔離ではない。一次の防御は「実行できる人を限る」ことにある。

## 1. 起動経路と実行できる人

**Requirement ID: `CC-PSRUN-01`**

起動経路は次の 2 つだけ。どちらも Discord 上の人の操作を必要とする。実行する HTTP API・定期実行・
セッションからの呼び出し口は持たない。

| 経路 | 対象テキスト | 返信先 |
|---|---|---|
| `/powershell command:<テキスト>` | 引数 | スレッド内ならそのスレッド。それ以外は応答からスレッドを作る (作れないときは応答に直接) |
| セッションスレッドのメッセージに 👈 か 🙏 のリアクション | 付けた先の本文のコードブロック (§2) | そのメッセージへの返信 |

実行できるのは次の**全部**を満たす人だけ。

1. 本社 Discord の Bot である。子会社 guild と Slack からは実行できない (子会社は無反応、Slack は不可と返す)。
2. 社員名簿の役職が `host_shell` (執行役員) を満たす。
3. `CONCORDIA_POWERSHELL_OPERATOR_IDS` に Discord ユーザ ID が載っている。**未設定なら誰も実行できない**。

設定画面のアクション別ポリシーと絵文字の上書きは、この判定を変えられない。
単発の絵文字投稿 (「直前のメッセージへのリアクション」扱い) では実行しない。

## 2. リアクションで実行するテキスト

**Requirement ID: `CC-PSRUN-02`**

- **コードブロックの中身だけ**を実行する。コードブロックが無いメッセージ (地の文・インラインコードを含む) は
  実行せず理由を返す。お礼などのつもりで付けたリアクションで発言が動かないようにするため
  (2026-12-01 neco 回答「コードブロック必須で提出」)。
- 対象は言語指定なし・`powershell`・`ps1`・`ps`・`pwsh` のブロックで、**ちょうど 1 つ**のときだけ実行する。
  2 つ以上・別言語だけ・閉じていないブロックは実行せず理由を返す。
- 中身が空、または 6000 文字超は実行しない。
- `/powershell` は引数のテキストをそのまま実行するので、コードブロックは要らない。

結果の返信のコードブロックは言語 `text` にする。結果へリアクションしても実行されない。

## 3. 実行

**Requirement ID: `CC-PSRUN-03`**

- `powershell.exe` (Windows PowerShell 5.1、`%SystemRoot%` 配下の絶対パス) を
  `-NoLogo -NoProfile -NonInteractive -OutputFormat Text -Command` で起動する。shell は挟まない。本文は Base64 にして
  固定の前置き (UTF-8 の設定) から読み込む。`-EncodedCommand` は標準エラーが CLIXML になるので使わない。
- 入出力は UTF-8。標準入力は閉じる。
- 子プロセスへ渡す環境変数は Windows の基本の許可一覧だけ。Cc が持つトークンや鍵は渡らない。
- 作業フォルダは `CONCORDIA_POWERSHELL_CWD` (未設定なら Cc の workspace root)。存在しなければ実行しない。
- 時間制限は `CONCORDIA_POWERSHELL_TIMEOUT_SEC` (既定 60、1〜600)。超えたらプロセスツリーごと止める。
  範囲外の値は実行せず設定エラーを返す。
- 標準出力・標準エラーはそれぞれ 512 KiB まで保持し、超えた分は捨てて切り詰めたと示す。
- 同時に実行するのは 1 件。実行中の要求は断る。

## 4. 実行前の検査とブロック

**Requirement ID: `CC-PSRUN-04`**

実行前にテキストを検査し、該当すれば実行しない。返信と監査ログには**分類だけ**を残し、該当した文字列と
本文は写さない。

| 分類 | 止めるもの (代表例) |
|---|---|
| `credential_prompt` 資格情報の入力要求 | `Get-Credential` / `Read-Host` / `-Credential` 引数 / `PromptForCredential` / `runas` / `net use … /user` / `net user <名前> <値>` |
| `secret_conversion` 秘密値の変換・平文化 | `ConvertFrom-SecureString` / `ConvertTo-SecureString` / `SecureStringToBSTR` / `PtrToString*` / `.Password` / DPAPI / `-AsPlainText` |
| `credential_store` 資格情報の保管庫 | `cmdkey` / `vaultcmd` / PasswordVault / `Get-Secret` / クリップボード / `git credential` / `gh auth token` / クラウド CLI のトークン取得 / SAM・LSASS / Wi-Fi の鍵表示 |
| `secret_file` 秘密ファイル | `.env` / `*.pem` `*.pfx` `*.ppk` `*.key` / `id_rsa` 等 / `.ssh` / `.spawn.token` `*.token` / `config.enc` / `concordia.secret.key` / Vault / `.aws` `.kube` `.npmrc` `.netrc` `.git-credentials` / ブラウザの保存情報 / PowerShell の入力履歴 / パスワードの横断検索 / `*` の一括読み取り |
| `secret_env` 秘密の環境変数 | `$env:` の名前に TOKEN・KEY・SECRET・PASSWORD・CREDENTIAL・AUTH 等を含む参照 / `Env:` ドライブの一覧・読み取り / `GetEnvironmentVariables` |
| `external_transfer` 読み取りと外部送信 | 通信コマンドとファイル・クリップボード・環境の読み取りの併用 / ファイルのアップロード指定 |
| `uninspectable` 検査できない実行 | `Invoke-Expression` / `-EncodedCommand` / Base64 の復号 / `ScriptBlock::Create` / `Add-Type` / アセンブリ読み込み / `& $変数`・`& (式)` / 別のシェル (`powershell` `pwsh` `cmd` `wsl` `bash`) / `[char]` の組み立て / `node -e` `python -c` |

検査はバッククォートと引用符・文字列連結による言い換えを均してから当てる。既存のスクリプトや実行ファイルの
中身、変数で組み立てたパスまでは見ない。

## 5. 結果の返信と伏せ字

**Requirement ID: `CC-PSRUN-05`**

- 終了コード・所要時間・標準出力・標準エラーを返す。長い場合は切り詰め、`stdout.txt` / `stderr.txt` を添付する。
- 返信前に、秘密鍵ブロック・JWT・各社のキー形式・`Bearer` / `Basic`・URL 内の資格情報・秘密らしい名前の
  `名前=値`、そして Cc プロセスが持つ秘密環境変数の値そのものを伏せる。
- メンションは展開しない。

## 6. 監査ログ

**Requirement ID: `CC-PSRUN-06`**

実行の use case に届いた全ての要求を `powershell_command_audit` に残す。実行した要求だけでなく、権限で拒否した
もの・ブロックしたもの・断ったもの (長さ超過・実行中・設定不備) も記録する。起動経路の手前で終わるもの
(本文を取り出せないリアクション・単発の絵文字・Slack) は実行対象が無いので記録しない。

- 項目: 時刻、実行者、経路、guild / channel / message、本文、本文の長さ、判定、分類、状態、終了コード、所要時間、作業フォルダ。
- 本文は検査を通ったものだけを、伏せ字をかけて保存する。ブロックしたものは本文を保存しない。出力は保存しない。
- 実行前に記録できなければ実行しない。
- `GET /v1/powershell/audit?limit=<1..200>` で新しい順に読む (読み取り専用)。

## 7. 実装ファイル

- `src/powershell/types.ts` — 要求と結果の型。
- `src/powershell/command-extraction.ts` — メッセージから実行するテキストを取り出す。
- `src/powershell/command-policy.ts` — 実行前の検査。
- `src/powershell/output-redaction.ts` — 出力と監査本文の伏せ字。
- `src/powershell/run-command.ts` — 権限・検査・監査・実行をまとめる use case。
- `src/powershell/process-runner.ts` — `powershell.exe` の起動 adapter。
- `src/powershell/settings.ts` — 設定の読み取りと検証。
- `src/powershell/result-message.ts` — 返信本文と添付の組み立て。
- `src/powershell/runtime.ts` — 本番の組み立て。
- `src/db/powershell-audit.ts` — 監査ログの migration と repository。
- `src/api/powershell-audit.ts` — 監査ログの読み取り API。
- `src/platform/reaction-workflow-powershell.ts` — 👈 🙏 の予約とリアクションからの起動。
- `src/discord/commands/powershell.ts` — `/powershell`。
- `src/discord/powershell-reply.ts` — Discord への返信の形。

## 8. 復旧

- すぐ止める: `CONCORDIA_POWERSHELL_OPERATOR_IDS` を空にして Cc を再起動する (誰も実行できなくなる)。
  リアクション経路だけなら設定画面のリアクション WF を OFF にすれば再起動は要らない。
- 元へ戻す: この変更を revert する。監査テーブルは残っても旧版の動作に影響しない。ただし schema 番号は
  戻せないため、revert するときは migration を残す。
