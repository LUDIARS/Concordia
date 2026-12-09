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

## 10. 組織キー予算への配線 (F18 B5)

組織キーで動かすワンショットは、[組織キー予算](org-key-budget.md) の「Cc 自身」の枠 (と本社・組織の段) に通す (§6.2、CC-OKB-INV-02・CC-OKB-INV-11)。
呼ぶ前に最大の費用を予約し、終わったら実額で精算する。予約が通らなければ CLI を起動しない。個人のログインへは落とさない。

### 10.1 流れ

1. キーの確認 (§4) の後、モデルを解決し、最大の費用を見積もる (§10.2)。
2. 予算の口 (`OrgKeyOneShotBudget.begin`、`src/org-budget/org-key-one-shot-budget.ts`) で予約する。予約は保存の口 (`OrgBudgetStore.reserve`) が `BEGIN IMMEDIATE` の 1 トランザクションで行い、
   停止スイッチ・必須の上限 (組織の段。既定値を持たない)・組織・本社・Cc 自身の枠の日と月を確かめる。通らなければ止めた記録を 1 行残し、次を返す:
   - `runClaude`: `{ ok: false, orgKeyBudgetRefused: true, exit_code: null, stderr: "org_key_budget_refused: <理由の符号>: ..." }`
   - `runTextCodex`: `{ ok: false, orgKeyBudgetRefused: true, stderr: 同じ形 }`
   文に金額・上限の値は入れない。費用台帳 (`cost_one_shot_calls`) には status `error` で 1 行残す。
3. 起動する (§10.2 の上限を付ける)。
4. 終わったら、出力の usage から実額を出して精算する (台帳に 1 行・予約を消す。1 トランザクション)。usage が読めない (時間切れ・中断・出力の形が違う) ときは
   見積もり額のまま `estimated` で確定する。起動できなかった (API を呼んでいない) ときは 0 で確定する。精算が失敗した予約は期限 (CLI の時間切れ + 5 分、30 分を下回らない) で台帳へ移る。
5. 精算の後にしきい値の見回り (`checkThresholds`) を呼ぶ (本体だけ。下の置き場を参照)。

予算の口の置き場 (`src/rules/org-key-one-shot-budget-slot.ts`):

- 本体 (`bootstrap/core.ts`) は、組織キー予算の組み立て (`org-budget-runtime`) の保存の口と `checkThresholds` を付けた口を入れる。
- 入れていないプロセス (chat-worker・workflow-worker など) は、そのプロセスの DB の上に保存の口を作る。同じ DB の `BEGIN IMMEDIATE` で書き手が 1 本ずつになるので、
  本体と worker が並行しても上限を超えない。worker からは持ち主への知らせを送れない (送り先の Bot は本体にある) ので、本体の 5 分ごとの見回りに任せる。
  依頼者を扱わないので HMAC の鍵は要らない。
- DB を開けないときは口を作らず、起動しない (`budget_unavailable`)。

### 10.2 見積もりと CLI の上限

Claude (`claude -p --bare`、`src/org-budget/one-shot-plan.ts`):

| 呼び出し | 予約する額 | CLI に付けるもの |
|---|---|---|
| 道具を使わない (`conversationOnly`) | API 1 回分: 入力 = プロンプトの上限 (今の推定の 2 倍) + 画像 1 枚 10,000 + CLI の前置き 40,000、出力 = 16,000 を全部。入力は一番高い入力の単価 (1 時間のキャッシュ書き込み) で数える | `CLAUDE_CODE_MAX_OUTPUT_TOKENS=16000`、`--max-budget-usd <予約額>` |
| 道具を使う | CLI の上限 (既定 1 USD、呼び出し元が `maxBudgetUsd` で変えられる) + 最後の 1 回分 (文脈の窓 1,000,000 を全部読み、出力 32,000 と Web 検索 8 回を全部使う) | `CLAUDE_CODE_MAX_OUTPUT_TOKENS=32000`、`--max-budget-usd <CLI の上限>`、`--disallowedTools Agent,Task` |

- CLI は予算を API の呼び出しの後で確かめるので、上限を超えるのは最後の 1 回分まで。それを予約に足す。並行の子エージェント (Agent・Task の道具) は呼び出しが重なりこの見積もりを外れるので使わせない。
- 単価の無いモデル・短い別名は見積もらない (予約が通らず起動しない)。単価は `src/cost/price-table.ts` が正本。
- Codex (`codex exec`) は 1 回の実行の中のモデルの呼び出しの回数と出力の上限を CLI で固定できず、最大の費用を出せない。組織キーの OpenAI の単価も単価表にまだ無い。
  そのため予約は通らず、**組織キーでの Codex のワンショットは閉じたまま** (止めた記録 `uncountable` が残る)。開けるには、1 回の実行の費用の上限を決める手段と OpenAI の単価が要る。

### 10.3 usage の読み方

- 道具を使わない文の呼び出し・道具を使う呼び出しは `--output-format json` で受け、result の出来事の `result` (最後の回答の文) だけを呼び出し元へ返す。画像の経路は今の stream-json の result の行を読む。
  result が失敗 (予算切れ `error_max_budget_usd` など) なら失敗として返し、理由を stderr に足す。
- 精算の usage は `modelUsage` (モデルごとの累計) を足し合わせて作る (`src/org-budget/one-shot-usage.ts`)。CLI が出す `total_cost_usd`・`costUSD` は使わない。
  キャッシュ書き込みは 5 分・1 時間の内訳があればそれを、無ければ全部 1 時間として数える。Web 取得の回数は全体の `usage.server_tool_use` から読む。
- 複数のモデルを使ったときは、足した usage を一番高いモデル (単価の無いモデルがあればそれ。その場合は見積もり額のまま `estimated`) で精算する。

### 10.4 呼び出し元を Cc 自身の推論に限る (CC-OKB-INV-11)

- ワンショットの呼び出し元は `{ kind: "cc-self", purpose }` だけを名乗れる (`src/org-budget/one-shot-caller.ts`)。`purpose` は小文字の英数字・`-`・`:` の 64 文字まで (依頼者の ID や本文を入れさせない)。
  依頼者・人・会社・セッションなど、ほかの項目を持つ呼び出し元は予算に触れずに断る (`not_self_inference`)。予約は常に「Cc 自身」の枠 (`launch_kind = self`、セッション・依頼者の印なし) で取る。
- 相談 API (依頼者の相談に答える経路、`src/consultation/api/`) はワンショットの起動とその予算の口を import しない。依存のテストで固定する。
- `runClaude` の `purpose`・`maxBudgetUsd`、`runTextCodex` の `purpose` で目的と上限を渡す。`purpose` は台帳に書かず、ログにだけ出す。

### 10.5 受入条件

8. 組織の段の上限が無い・停止スイッチが入っている・Cc 自身の枠・本社・組織の段の日か月を超える・見積もれないときは、CLI を起動せず `org_key_budget_refused:` で始まる理由を返し、止めた記録を残す。
9. 起動するときは予約が 1 行あり (Cc 自身の枠、セッション・依頼者の印なし)、CLI に §10.2 の上限が付く。
10. 終わったら台帳に 1 行 (実額、分からなければ見積もり額で `estimated`) が残り、予約が消え、本体では精算の後にしきい値の見回りが走る。
11. 本体と worker が同じ DB に別の接続で同時に予約しても、組織の段を超えない。
12. 依頼者・セッションを持ち込む呼び出し元は断り、相談 API はワンショットを import しない。
13. 組織キーの Codex のワンショットは、見積もれないので起動しない。

検証: `src/org-budget/org-key-one-shot-budget.test.ts`、`one-shot-plan.test.ts`、`one-shot-usage.test.ts`、`one-shot-caller.test.ts`、`one-shot-dependencies.test.ts`、
`src/rules/claude-result.test.ts`、`claude-runner.test.ts`、`patrol-codex-runner.test.ts`。
