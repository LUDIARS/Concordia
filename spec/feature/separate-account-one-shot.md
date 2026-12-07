---
title: Concordia 自身のワンショット推論を別アカウントの API キーに固定する
id: SPEC-CC-SEPARATE-ACCOUNT-ONESHOT
status: draft
domain: governance
---

# Concordia 自身のワンショット推論を別アカウントの API キーに固定する

> 所属ドメイン: [`governance`](../domains/governance.domain.json) (実装は `src/rules/`)
> 関連: [共有ワンショット起動](shared-one-shot.md) · [文章生成の実行先](shared-available-one-shot.md) · [設定リファレンス](../setup/config-reference.md)

## 1. 目的

Concordia 自身の推論 (投稿のガード、分類、要約、題名付け、巡回の文章生成、レポート、相談の安全確認など) は、
組織名義の API キー (以下「別アカウント」) で動かす。メンバー個人の契約 (その PC の CLI ログイン、OAuth) では動かさない。
別アカウントが使えないときは止める。個人のログインへ落とさない (fail-closed)。

決定の出所: 別アカウント方針 (2026-12-05) の「実行先の振り分け」「認証を固定する」と、設計書の段階 0 (A2)。

## 2. 設定 (env)

| env | 用途 | 未設定のとき |
|---|---|---|
| `CONCORDIA_ANTHROPIC_API_KEY` | `claude -p` のワンショット (`src/rules/claude-runner.ts` の `runClaude`) | 起動しない。結果は失敗 |
| `CONCORDIA_OPENAI_API_KEY` | `codex exec` のワンショット (`src/rules/patrol-codex-runner.ts` の `runTextCodex`) | 起動しない。結果は失敗 |
| `CONCORDIA_FEDERATION_INQUIRY_ACCEPT` | 拠点間ワンショット調査を受けるか (§6) | 既定 OFF。受けない |

- キーは Excubitor の Vault から Concordia の各プロセス (本体・各 worker) へ env で注入する。リポジトリ・`.env.example`・ログに書かない。
- 各プロセスは起動の先頭 (子プロセスを起動する処理より前) と `.env` の読み込み後に `sealSeparateAccountKeys()` を呼び、
  キーを読み取ってプロセスの env から外す。先に読んだ値を優先し、まだ無いキーだけを後から埋める。以後はモジュール内だけに持つ。
  Concordia が起動する他の子プロセス (対話セッション、git、PowerShell など) はキーを引き継がない。
- 親プロセスの `ANTHROPIC_API_KEY` はワンショットの子に素通しにしない (別アカウントのキーに置き換える)。
- 設定ページには項目として載り、値は出さず「設定済みか」の真偽だけを出す (`editable: false`)。

## 3. 起動の形

### 3.1 Claude (`claude -p`)

`-p` の直後に次を入れる (`SEPARATE_ACCOUNT_CLAUDE_ARGS`)。

| 引数 | 理由 |
|---|---|
| `--bare` | OAuth 資格情報・keychain を読まない。認証は `ANTHROPIC_API_KEY` だけになる |
| `--no-session-persistence` | 会話をディスクに残さない |
| `--setting-sources ""` | user / project / local の設定ファイルを読まない。bare でも設定ファイルは読まれ、設定の `env` は起動 env を上書きするため (作業先リポジトリの `.claude/settings.json` の `env.ANTHROPIC_BASE_URL` でキーが別の接続先へ送られる、など) |
| `--settings '{"env":{...}}'` | `ANTHROPIC_BASE_URL` / `ANTHROPIC_AUTH_TOKEN` / `CLAUDE_CODE_USE_BEDROCK` / `CLAUDE_CODE_USE_VERTEX` / `CLAUDE_CODE_USE_FOUNDRY` を空に固定する |

子の env (許可リスト方式):
- 親の env から `ANTHROPIC_*` と `CLAUDE_*` を丸ごと除く。例外は `CLAUDE_CODE_GIT_BASH_PATH` だけ。
  ほかに `OPENAI_*` / `CODEX_*` / `CLAUDECODE` / `AWS_BEARER_TOKEN_BEDROCK` / Concordia 自身のキーの env 名を除く。
- そのうえで次だけを入れる:
  - `ANTHROPIC_API_KEY=<別アカウントのキー>`
  - `CLAUDE_CONFIG_DIR=<Concordia が起動ごとに作る空のフォルダ>` (利用者の ~/.claude を読ませない。終了時に消す)
  - `CLAUDE_CODE_SUBPROCESS_ENV_SCRUB=1` (子の Bash などへ資格情報の env を渡させない)

共有ライブラリ `@ludiars/one-shot` の起動は個人契約前提で API キーを外すので、実行ファイルとモデル指定の解決だけを
`prepareOneShot` に任せ、env は組み立て済みのものに差し替えて起動する (`src/rules/separate-account-spawn.ts`)。
起動の adapter は provider ごとに、キーとログイン場所の分離 (Claude は `CLAUDE_CONFIG_DIR`、Codex は `CODEX_HOME`) が揃っていなければ起動しない。

### 3.2 Codex (`codex exec`)

- 起動ごとに一時フォルダの中に空の `CODEX_HOME` を作り、`CODEX_API_KEY=<別アカウントのキー>` を渡す。
  個人の `~/.codex/auth.json` を読ませない。一時フォルダは終了時に消す。
- `exec` の直後に `-c cli_auth_credentials_store="file"` を入れ、OS の資格情報保管庫を使わせない。
- 子の env は §3.1 と同じ許可リストで絞る。

### 3.3 この方法で外せないもの

- 管理者が端末に置く managed 設定 (policy) は `--setting-sources` でも `--safe-mode` でも外れない。
  `forceLoginMethod`・`apiKeyHelper`・`env` などが managed 設定にある PC では、その値が優先される。
  別アカウントで動かす PC には、個人ログインを強制する managed 設定を置かない。
- Codex も管理者の設定 (`/etc/codex` など、システム側の設定) は `CODEX_HOME` を替えても読まれうる。

## 4. 止めたときの扱い

- キーが無い (未設定・空白・空白を含む値) とき、CLI を起動せず次を返す:
  - `runClaude`: `{ ok: false, separateAccountUnconfigured: true, exit_code: null, stderr: <理由> }`
  - `runTextCodex`: `{ ok: false, separateAccountUnconfigured: true, stderr: <理由> }`
  - `runAvailableText`: どちらのキーも無ければ同じく `separateAccountUnconfigured: true`
- 理由の文は `separate_account_unconfigured:` で始まり、別アカウントが未設定で止めたこと・個人ログインでは動かさないこと・
  設定する env 名を書く。キーの値は含めない (`isSeparateAccountUnconfigured(stderr)` で判定できる)。
- 呼び出し側は失敗として扱う (既存の「失敗したら skip / 失敗を返す」経路にそのまま乗る)。利用者に stderr を見せる経路では、
  この文がそのまま停止理由になる。
- 費用台帳 (`cost_one_shot_calls`) には status `error`、`metadata_json.error = "separate_account_unconfigured"` で 1 行残す (Claude・Codex とも)。
- キーが無効なときは CLI が認証エラーで終わり、失敗として返る (§8)。

## 5. 文章生成の実行先 (`runAvailableText`)

- 実行先は「別アカウントのキーが設定されている provider」だけで決める (`src/rules/separate-account-text-model.ts`)。
  両方あれば tier 表の先頭 (Claude)、片方ならその provider、どちらも無ければ起動しない。
- 個人契約の残量 (使用量 API、Codex の残り枠) は読まない。失敗しても別の provider でやり直さない。

## 6. 秘密が残らないこと

- キーは子プロセスの env にだけ入る。引数・標準入力・プロンプト・ログには入らない。
- 戻り値の stdout / stderr、費用台帳へ渡すプロンプトとエラー文は `redactSecrets` を通す。キーの値と、`sk-` で始まる
  API キーらしい並び (CLI が一部を伏せて出す `sk-inval***test` の形を含む) を `[redacted]` に置き換える。
- 費用台帳に残るプロンプト全文の保存期間の扱いはこの仕様の範囲外 (保存期間と削除の仕様で扱う)。
- `.gitignore` は `.env` / `.env.*` / `.env.secrets` / `.spawn.token` / `.bounty-operator.token` / `concordia.secret.key` を除外する。

## 7. 別アカウントへ寄せていない起動・寄せた結果止まる経路

| 経路 | 場所 | 扱い |
|---|---|---|
| Notion の取り込み (claude.ai コネクタ経由) | `src/rules/notion-source-mcp.ts` | **寄せた結果止まる**。claude.ai のコネクタは個人ログインが前提で、`--bare` の API キー起動では使えない。「コネクタ無し」(キー未設定なら実行失敗) で取り込みが止まる。組織の Notion 連携は別途決める |
| リアクションワークフローの headless 実行 | `src/discord/bot.ts`、`src/slack/bot.ts` → `src/platform/reaction-workflow-headless-gate.ts` | **止める**。他人の投稿を材料に agentic に動き、`--bare` では hooks・CLAUDE.md が外れる。「専用設定フォルダ + API キー」方式へ移すまで起動せず `reaction_workflow_headless_suspended` を返す |
| 拠点間ワンショット調査 | `src/federation/inquiry-runner.ts` | **既定 OFF** (`CONCORDIA_FEDERATION_INQUIRY_ACCEPT=1` のときだけ受ける)。読み取り範囲の見張りを `--settings` の PreToolUse フックで掛けていて `--bare` へ寄せられず、2026-12-06 (T7) から、`1` にしても別アカウントで動かせるまでは調査を断る (受付ログだけ残す)。別アカウント化は別タスク |
| 雑務 (`claude -p` / `codex exec`) | `src/chores/cli.ts` | 新規受付は停止済み (処理中の run だけ扱う)。寄せない |
| 相談セッション・作業セッション (対話) | `src/consultation/`、`src/control/spawner.ts` | 対話セッションで hooks・スキルが要る。`--bare` は使えない |
| クラウド実行 | `src/cloud-work/` | claude.ai / ChatGPT のログインが前提で API キーへ移せない。「本人だけが起動できる」経路として据え置き |
| 使用量・モデル一覧の取得 | `src/cost/codex-rate-limits.ts`、`src/cost/agy-usage-fetch.ts`、`src/model-catalog/codex-provider.ts` | 推論ではなく個人契約の残量・一覧の読み取り。残量の収集そのものの扱いは別の改修で決める |
| 巡回の文章生成の振り分け | `src/rules/patrol-text-runner.ts` | 起動そのものは本仕様の `runClaude` / `runTextCodex` を通る (キーが無ければ止まる)。振り分けは個人契約の残量を読まず、別アカウントのキーの有無だけで Haiku / Luna を選ぶ (`separateAccountTextModel`、CC-PATROL-10。T9a [個人契約での自動起動の停止](personal-contract-auto-stop.md) §残量による振り分け) |

## 8. 実機での確認

確認日 2026-12-06。Claude Code 2.1.337、codex-cli 0.172.0。確認した PC は Claude Code・Codex とも個人ログイン済み。
組織の有効なキーはまだ無く、**有効なキーでの確認は未実施**。

| 確認 | 結果 |
|---|---|
| `runClaude` (キー無し) | CLI を起動せず `separate_account_unconfigured` で失敗 |
| `runClaude` (ダミーキー `sk-ant-invalid-test`) | `claude` が `Invalid API key` で終了 (exit 1)。個人ログインでは動かなかった |
| `claude -p --bare --setting-sources "" --settings <固定>` をキー無しで直接起動 (既定の設定フォルダ・専用フォルダとも) | `Not logged in` で終了。個人ログインでは動かなかった |
| 作業先の `.claude/settings.json` に `env.ANTHROPIC_BASE_URL` (届かない接続先) を置いて `--bare` だけで起動 | 設定の接続先へつなぎに行き時間切れ (設定の env が効くことを確認) |
| 同じ条件に `--setting-sources ""` を足す | 設定を読まず `Invalid API key` で終了 |
| 親の env に `ANTHROPIC_BASE_URL` (届かない接続先) を置き `--settings` で空に固定 | 既定の接続先で `Invalid API key` (固定が効く) |
| `--bare` と `--safe-mode --tools= --strict-mcp-config --disable-slash-commands` の併用 | 併用できる (`Invalid API key` で終了) |
| `runTextCodex` (キー無し) | CLI を起動せず `separate_account_unconfigured` で失敗 |
| `runTextCodex` (ダミーキー `sk-invalid-test`) | `codex exec` が 401 `invalid_api_key` で終了。個人ログインでは動かなかった。返った文のキーの一部は `sk-[redacted]` に伏せられた |
| `codex exec` を空の `CODEX_HOME`・キー無しで直接起動 | 401 (認証ヘッダ無し) で終了 |

## 9. 受入条件

1. `CONCORDIA_ANTHROPIC_API_KEY` が無いとき、`runClaude` は CLI を起動せず失敗し、stderr が `separate_account_unconfigured:` で始まる。
2. キーがあるとき、`claude` は §3.1 の引数付きで起動し、子の env には `ANTHROPIC_API_KEY`・空の `CLAUDE_CONFIG_DIR`・
   `CLAUDE_CODE_SUBPROCESS_ENV_SCRUB=1` が入り、ほかの `ANTHROPIC_*` / `CLAUDE_*` (許可したもの以外)・OAuth 系・親の
   `ANTHROPIC_API_KEY`・`CONCORDIA_ANTHROPIC_API_KEY` は渡らない。
3. `CONCORDIA_OPENAI_API_KEY` が無いとき、`runTextCodex` は CLI を起動せず失敗する。あるときは空の `CODEX_HOME`・`CODEX_API_KEY`・
   ファイルだけの資格情報保管で起動する。
4. `runAvailableText` は個人契約の残量を読まず、キーのある provider だけで実行先を決める。
5. 起動時にキーはプロセスの env から外れる。
6. キーの値が理由の文・戻り値・費用台帳・ログに現れない。
7. キーが無効なとき CLI は認証エラーで終わり、個人ログインでは動かない (§8、ダミーキーで確認)。

検証: `src/rules/separate-account-auth.test.ts`、`separate-account-key.test.ts`、`separate-account-spawn.test.ts`、
`claude-runner.test.ts`、`patrol-codex-runner.test.ts`、`available-text-runner.test.ts`、
`src/platform/reaction-workflow-headless-gate.test.ts`。
