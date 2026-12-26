---
type: feature
title: "Delegation Templates — 設計"
description: "AI エージェント間の作業委託フレームワーク。Claude / Codex / codex-sdk (Satelles ヘッドレス) / Gemini / gemma4-12 (ローカル LLM) をテンプレート呼び出し名で発火し、Concordia が resolve + spawn + 履歴記録を管理する。spawn + render、Cc管理のmodel/effort確認、コミット代行を扱う。"
service: concordia
domain:
  - agent-delegation
  - delegation-launch
  - delegation-provider
  - parttimer-review-scheduling
  - runtime-orchestration
tags:
  - delegation
  - llm
  - spawn
  - claude
  - codex
  - codex-sdk
  - satelles
  - sqlite
  - rest-api
  - lifecycle
status: implemented
updated: 2026-10-04
---

2026-10-04 neco 指示: Sol の標準プロファイルは `sol-6-1` / gpt-6.1-sol / 初期 medium
に統合し `sol-xhigh` を廃止する。Sonnet は `sonnet-5-5` / claude-sonnet-5-5 にする。
effort は基本可変で、`movable` を名前・表示から外す。Opus / Fable は `opus-5-5` /
`fable-5-1` に改名し、初期 medium と実行中変更入口を維持する。
旧 `sol-mid` / `sonnet-mid` / `*-movable` は呼び出し互換として解決するが選択肢には重複表示しない。
2026-11-20 (neco 指示「Delegation template も古いね」、Actio eddd123d): call_name から版と廃止した役割を外した
(`opus-5-5`→`opus`、`sonnet-5-5`→`sonnet`、`fable-5-1`→`fable`、`sol-6-1`→`sol`、`terra-xhigh`→`luna-xhigh`、
`claude-sonnet-5-ask`→`sonnet-ask`、`claude-sonnet-5-walk`→`sonnet-walk`、`design-hard-fable5`→`design-hard-fable`)。
旧名は解決表で新名へ引き、既存行は migration 149 で改名する (spec/feature/model-role-map.md §委託テンプレートの名前)。
ID・prompt 編集履歴・モデル pin・run 履歴を保ち、名前衝突は上書きせず停止する。
以下の旧プロファイル記載よりこの更新を優先する。価値 UX-CC-AD-W1。


# Delegation Templates — 設計

> 所属ドメイン: [`agent-delegation`](../domains/agent-delegation.domain.json) · [`delegation-launch`](../domains/delegation-launch.domain.json) · [`delegation-provider`](../domains/delegation-provider.domain.json) · [`parttimer-review-scheduling`](../domains/parttimer-review-scheduling.domain.json) · [`runtime-orchestration`](../domains/runtime-orchestration.domain.json)

> AI エージェント間の作業委託フレームワーク。 Claude / Codex / Gemini が
> 「呼び出し名」 で別エージェントに作業を投げ、 Concordia がテンプレ resolve
> + spawn + 履歴記録までを面倒見る。 v0.1 範囲は spawn + prompt render まで
> (auto-inject は別 PR / Lictor 改修)。

## 1. 動機

各エージェントは得意分野が異なる:
- Claude (Opus 4.7): 設計判断、 大規模 refactor、 横断レビュー
- Codex (GPT-5.3): 1-2 ファイルの局所的修正、 高速 typing
- Gemini: (枠だけ用意)

Claude が設計書を仕上げて Codex に実装を投げる、 Claude がレビューして Codex に
修正を投げる、 といった分業のために 「タスクテンプレ」 を予め登録しておき、
呼び出し名で発火できるようにする。

## 2. データモデル (SQLite)

```
delegation_templates
  id (uuid pk)
  call_name (unique, ^[a-z][a-z0-9_-]{0,63}$)
  title (人間向け 1 行)
  description (いつ使うか)
  target_provider ("claude" | "codex" | "codex-sdk" | "gemini" | "gemma4-12")  -- gemma4-12=ローカル LLM レーン (§13、 旧名 gamma) / codex=Windows native ターミナルレーン (2026-08-25 に正規レーンへ復帰。保存時の codex-sdk への正規化は撤回し、入力値をそのまま保持する) / codex-sdk=Satelles ヘッドレスレーン (§13.2)
  model (NULLABLE TEXT — spawn する CLI に `--model` で渡す。 null = provider CLI の config 既定 / gemma4-12 は gemma4:12b)
  prompt_template (TEXT、 ${var} placeholder)
  input_schema (JSON 配列: [{name, type, required, description, default?}])
  default_cwd (NULLABLE TEXT)
  project (NULLABLE TEXT)  -- 対象プロジェクト名 (cwd と別。 famulus auto-model のヒント等)
  is_active (INTEGER 0/1)
  category (TEXT NOT NULL DEFAULT 'employee')  -- 雇用形態カテゴリ (§2.1)
  created_at, updated_at (epoch ms)

delegation_runs
  id (uuid pk)
  template_id (fk, ON DELETE SET NULL)
  call_name (denormalized — テンプレ削除後も履歴を保つ)
  target_provider
  args_json (TEXT, 入力 args の JSON)
  rendered_prompt (TEXT)
  prompt_file_path (TEXT, 書き出した md path)
  spawn_pid (INTEGER NULL — spawn 失敗時 NULL)
  spawn_command (TEXT, JSON 配列)
  triggered_by (TEXT, free-form caller identifier)
  status ("pending" | "spawned" | "spawn_failed" | "running" | "completed" | "failed")
  error (TEXT NULL)
  effort_level, effort_source, effort_bucket, effective_model
  effort_decision_id (INTEGER NULL, `@ludiars/blackbox` decision ledger id)
  finished_at (epoch ms NULL)
  created_at
```

### 2.1 category (雇用形態カテゴリ)

delegation を「どう起動されるか」で分類する。 単一情報源は
`src/db/delegation-repo.ts` の `DELEGATION_CATEGORIES` (zod / UI / portable が参照)。

| 値 | 表示名 | 意味 | 例 |
|----|--------|------|-----|
| `employee` | 従業員 | セッションワーカー。 spawn で対話セッションとして起動する汎用実装レーン | `fable-mid`, `sol-xhigh`, `sonnet-mid`, `task-process` |
| `freelancer` | フリーランサー | caller (`delegation_invoke` / call_only) で呼び出す特化型指示タスク | `impl-from-design`, `design-hard-fable5`, `review-duo` |
| `parttimer` | パートタイマー | スケジューラ (cron / morning) または監視イベントが起動する短期の運用タスク | `morning-tasks`, `ludiars-review-daily-dual`, `vultus-catalog-refresh-daily`, `ci-failure-fix`, `deps-sweep-repo` |
| `test-qa` | テスト・QA | Test Forum の投稿検知で Cc が自動起動する検証タスク (spec/feature/revisor-test-forum-sync.md) | `test-qa` |

- 既定は `employee` (既存 DB の行は列追加 migration で employee に埋まる。 seed テンプレは boot upsert で正しい値に上書き)。
- `GET /v1/delegation/templates?category=<値>` で絞り込み可 (不正値は 400)。
- `parttimer` は inject の書式を変える唯一の category である
  (`spec/feature/delegation-parttimer-inject.md`)。 タスク本文を prompt file の先頭にそのまま置き、
  実装マニュアル・why・着手時バンドル・完了条件チェックリスト・Memoria 起票・コミット代行は載せない。
  完了判定の feature branch 要求 (`verifyCompletionEvidence`) も適用しない。
  完了判定には `delegation_runs.category` へ起動時に保存した値を使い、後からのテンプレート編集や
  同名テンプレートによって判定が変わらないようにする。
  それ以外の category は表示・分類のためのメタデータで、 spawn 経路の挙動は変えない
  (spawn 可否の制御は従来どおり `call_only`)。
- `parttimer` の完了時メンションは Cc が `admin.mention_user_id` を解決して inject の footer へ
  具体値で埋める (2026-08-08 neco 指示)。 委託先に `GET /v1/admin/state` を引かせていた頃は
  本文の `${mention_user_id}` がテンプレ変数展開で空へ潰れ、 `<@> ` が届いていた。

### 2.2 platform / site overrides

**Requirement ID: `SPEC-DELEGATION-TEMPLATE-OVERRIDES`**

`delegation_template_overrides` は共通テンプレートに対する部分上書きを持つ。適用順は
base → 実行 platform (`win32` / `darwin`) → federation site ID で、より具体的な site が勝つ。
上書きできるのは `target_provider`、`model`、`default_cwd`、`runtime_options_json`、`is_active`
だけである。runtime options は shallow merge し、未知キーは保存時・解決時ともに拒否する。

ローカル invoke は process platform と拠点設定の site ID で解決する。federation 経由では
site が handshake で申告した platform と site ID を本社が使い、解決済みテンプレだけを
config snapshot として配る。override 行自体は配らないため、他拠点の設定を露出しない。

### 2.3 拠点ごとの category 既定値

**Requirement ID: `SPEC-DELEGATION-SITE-CATEGORY-DEFAULTS`**

拠点ではパートタイマーを既定で動かさず、使いたいものだけを個別にオンにする
(2026-10-23 ユーザ指示「パートの既定値は OFF、プラグイン的に追加して気に入ったものだけ ON」。
MELPOT 拠点で不要なパートタイマーが動いていたことが発端)。

- `delegation_category_defaults(scope_kind='site', scope_key, category, is_active)` が拠点の既定を持つ。
  行が無いときは組み込み既定 (`BUILTIN_SITE_CATEGORY_DEFAULTS`: `parttimer` はオフ) に従う。
  本社 (site ID なし) と組み込み既定に無い category は、既定で止めない (従来どおり)。
- 解決順は base → platform override → 拠点の category 既定 → 拠点のテンプレ別 override。
  テンプレ別の site override の `patch.is_active` が例外として既定に勝つ。
  既定がオンでもテンプレ自体が `is_active=0` なら動かさない (既定はオフ方向にだけ働く)。
- API (`/v1/delegation/site-category-defaults`):
  - `GET /:site/:category` — その category のテンプレ一覧と、既定・例外・実効の状態
  - `PUT /:site/:category` `{ is_active: boolean | null }` — 拠点の既定。`null` で組み込み既定へ戻す
  - `PUT /:site/:category/templates/:identifier` `{ enabled: boolean | null }` — テンプレ別の例外。
    site override の `is_active` だけを足し外しし、他の patch キーは保つ。`null` で外し、patch が空なら override を消す
- WebUI: Delegation ページの「拠点のパートタイマー」。拠点 ID は `/v1/federation/site` の自拠点を既定にし、
  本社では管理したい拠点 ID を入れる。
- cron 発火・手動 invoke とも `DelegationService.invoke` の解決を通るので、既定オフのテンプレは
  `template is inactive` で起動しない。

## 3. テンプレ render

- `${var_name}` を args[var_name] で置換
- `${var_name:default}` で default
- args に required な変数が無ければエラー
- input_schema の `type` は `"string" | "number" | "boolean"` のみサポート (v0.1)
- 入力検証で zod を使う

## 4. invoke flow (v0.1)

1. POST /v1/delegation/invoke `{ call_name, args, cwd?, extra_prompt?, triggered_by?, spawn?, request_key? }`
   - `request_key` (任意、200 字まで) は同一キー。 run id をキーから決め (`src/delegation/request-key.ts`)、
     同じキーの run が既にあれば新しい run を作らず `{ ok, reused: true, run, run_id, status, terminal, ... }` を返す。
     呼び出し元が run id を保存して実行状況を二重に持たないための口 (ナレッジフロー KF-8、2026-11-29)。
     常駐サイドカーの親からの invoke とは併用できない (400 `request_key_not_supported_for_sidecar`)。
2. テンプレ resolve → input_schema validate → render
   - `extra_prompt` (任意) があれば render 結果の末尾に「## 追加の初回指示（人間）」として
     追記する。テンプレ render とは別経路で、起動時に人間が渡す追加指示(全テンプレ共通)。
     prompt file・`run.rendered_prompt`・response の `rendered_prompt` すべてに載る。
3. rendered_prompt を `<concordia-data>/delegation/<run_id>.md` に保存
4. `spawn !== false` の場合: `/v1/spawn` 相当の処理を内部実行
   - `template.model` があれば spawn args に `--model <model>` を付与 (Lictor が下層 CLI へ透過)。 null なら付けず provider CLI の config 既定に委ねる
   - `template.model` (と one-shot の `overrides.model`) が役割名 (`opus` / `sonnet` / `haiku` / `fable` / `sol` / `astra` / `luna`、Claude は `[1m]` 可) なら、
     tier 選定の後・spawn の直前に role map でモデル ID へ解決する。明示 ID はそのまま。解決できない役割は spawn せず
     `delegation_model_role_unresolved:<role>` を返す。`effective_model` は解決後の ID (spec/feature/model-role-map.md §委託テンプレート、2026-11-19)
   - rendered_prompt の path を spawn 時 env `CONCORDIA_DELEGATION_PROMPT_FILE` で渡す
   - Claude / Gemini / gemma4-12 は Lictor の通常セッション経路で起動する
   - Codex Delegation は `target_provider` の値どおりに起動する。`codex` は wt.exe / Lictor 経由の Windows native ターミナルレーン (2026-08-25 復帰 — WSL/Satelles 経路が codex 認証ローテーションと lsass クラッシュで継続不能になったため。native の CreateProcessWithLogonW リークは sandbox 起動を外す運用で回避)。`codex-sdk` は Satelles ヘッドレス spawn (`spawner.ts` の `HEADLESS_SPAWN_PROVIDERS`、`satelles run` を detached child として直接起動、§13.2)。かつて行っていた永続化／起動境界での `codex` → `codex-sdk` 正規化は撤回した (`applyDelegationProviderPolicy` は pass-through)。2026-10-13 に既定の実装テンプレート (terra-xhigh / luna / impl-from-design / fix-bug / refactor / ci-failure-fix / github-issue-fix / kaizen-daily) を `codex-sdk` (runtime=native、`SATELLES_CODEX_SANDBOX=danger-full-access`) へ戻した。ターミナルレーンは shell の sandbox setup 失敗時に node_repl へ退避し、node_repl が `LICTOR_PORT` を継承しないため local PR 提出前で止まるため。WSL を使わないので 2026-08-25 の lsass クラッシュ経路は踏まない。Astra With Sidecar の親子 (astra-with-sidecar / sol-6-1) と、相談の起動テンプレートを兼ねる astra-mid は `codex` のまま (sidecar profile の provider 固定、相談の閉じ込め引数 `confinementArgsFor` が codex にしか無いため)。2026-10-14 に対話の forum-codex-session も `codex-sdk` (`satelles serve`) へ移した。`/v1/admin/spawn-session` のテンプレート起動は `forum-session-launch.ts` で判定し、forum_tag のテンプレートを相談でなく起動したときだけ内部フラグ `forumSessionHostAccess` を立て、spawner が operator の `danger-full-access` を渡す (Satelles 側は `CONCORDIA_SPAWN_ID` のある Cc 起動だけ受理)。閉じ込めの必要な相談はターミナルの `codex` へ落として閉じ込め引数を維持し、相談には枠なしを渡さない (**Requirement ID: `SPEC-DELEGATION-FORUM-SATELLES`**)
   - 2026-10-15 (neco 指示): Satelles 起動の Codex は会話が届かずコンソールごと落ちることがあったため、既定の Codex テンプレート (sol-6-1 / terra-xhigh / luna / astra-mid / astra-with-sidecar / impl-from-design / fix-bug / refactor / ci-failure-fix / github-issue-fix / kaizen-daily / ludiars-status-daily / daily-review-autofix / ludiars-review-daily-dual / forum-codex-session) をすべて Lictor 経由のターミナル `codex` へ戻した。`LICTOR_PORT` は Lictor が子へ渡すので維持される。ターミナルレーンが止まった原因 (Windows の sandbox 準備失敗 "setup refresh had errors" → config.toml の `node_repl` MCP へ退避 → `node_repl` は env を引き継がず `LICTOR_PORT` が無い) は次で塞ぐ: spawner は信頼できる起動 (`CONCORDIA_DELEGATION_RUN_ID` が spawn id と一致する委託、または `forumSessionHostAccess`) で operator 設定 `SATELLES_CODEX_SANDBOX=danger-full-access` のときだけ子 env に `LICTOR_CODEX_SANDBOX=danger-full-access` を入れ、request / ambient の同名値は大文字小文字を問わず消す。Lictor は `LICTOR_CODEX_SANDBOX` を TUI の `--sandbox` / `--ask-for-approval never` と App Server の thread/turn sandbox に写し、config.toml が `[mcp_servers.node_repl]` を宣言していれば `-c mcp_servers.node_repl.enabled=false` で外す。信頼できない起動と閉じ込めた相談には渡さず、利用者の Codex 設定のままにする。`codex-sdk` レーン自体は残す (custom テンプレートの互換) (**Requirement ID: `SPEC-DELEGATION-CODEX-TERMINAL-HOST-ACCESS`**)
   - 2026-10-14: 既定の Codex テンプレート (astra-mid / astra-with-sidecar / sol-6-1) はすべて `codex-sdk` (Satelles、sandbox=danger-full-access) にする。`codex` レーンは Windows sandbox の setup refresh 失敗でシェルが起動できず node_repl へ退避し、node_repl は `LICTOR_PORT` を継承しないため Cc へ報告・終了できなかった。閉じ込めた相談だけは `forumLaunchProvider` が `codex` へ戻す。
   - 2026-12-06 (設計 v0.4 §5.1・§6、T9a): 起動の前に起点 (`InvokeInput.origin`: `self` / `self-automation` / `other`) を見る。個人契約 (この PC の CLI ログイン) で起動するのは `self` (持ち主本人の直接の操作) だけで、それ以外は run を作らずに `personal_contract_unattended_launch_refused` を返す。`origin` は呼び出し側のコードが付け、HTTP の body からは受け取らない。HTTP の `/v1/delegation/invoke` (MCP の `delegation_invoke`・スキル・ナレッジフロー) は `self-automation` として扱う。上の「信頼できる起動」(委託 run への operator の `danger-full-access`) も `origin=self` の run に限る。詳細と止めた機能の一覧は [個人契約での自動起動の停止](personal-contract-auto-stop.md)
5. delegation_runs に upsert
6. response: `{ run_id, rendered_prompt, prompt_file_path, spawn_pid, spawn_command }`

### 4.1 reasoning effort の成長型自動選択

Codex ファミリ (codex / codex-sdk) / Claude の delegation は、effort の明示指定がない場合に domain
`concordia.delegation.effort` の `@ludiars/blackbox` で起動前に1回だけ判定する。

優先順位は `overrides.reasoning_effort` → invoke の `options` → template の
`runtime_options` → blackbox 自動選択。明示値は学習判定を迂回する。自動値は provider
共通の `low | medium | high | xhigh` で、Codex は
`-c model_reasoning_effort=<value>`、codex-sdk と Claude は `--effort <value>` へ変換する。

live rule がない間は Haiku の one-shot 判定を教師に candidate rule を蓄積し、同じ
provider / effective model / call name / project / task bucket の判断が安定すると trial / auto rule へ昇格する。
run の `completed` は decision verdict `ok`、`failed` は `ng` として返し、誤った rule は
自己修復させる。LLM 判定が失敗した場合だけ task bucket ごとの決定的 fallback
（routine=low / implementation=medium / complex=xhigh）を使い、その回から rule は提案しない。

各 run には選択値・由来（`blackbox-rule` / `blackbox-llm` / `blackbox-fallback` または
明示指定元）・bucket・decision id を焼き込み、API から監査可能にする。

呼び出し側 (Claude / MCP / CLI) は spawn 後の Codex 端末に prompt を渡す責任を持つ
(v0.1 は手動。 ユーザが新規 tab で `cat <prompt_file_path>` などして貼る運用)。

### 4.2 明示指定の優先と worktree ブランチの自動付与 (Actio 31556a85)

2026-11-19 の人間の仕様判断「明示優先 + ブランチ名は自動で付ける」による。以前は次の 2 経路で、
呼び出し側が明示した作業場所が無視され、run が共有 main checkout で起動していた。

- `worktree: true` だけを渡し branch を渡さないと、`parseSpawnWorktree` が false に倒れて
  `none-by-design` (呼び出し元の cwd) で起動した (31556a85)。
- 親と同じリポへの委託では親の作業契約が適用され、契約の `work_location` / `work_branch` が
  明示した cwd / worktree / branch を無条件に上書きした。親が main に束縛されていると、
  `worktree: true` と feature branch を明示した委託が共有 main で起動した (1bb4f41d)。

規則:

1. 契約を持ち込むかどうかは従来どおり `contractAppliesToDelegation` が決める。呼び出し側が
   親の作業リポ (`repo_path`) の外の cwd を明示した委託には契約を適用しない (Actio 442bd0cc)。
2. 契約を適用する場合も、invoke body で明示された値は契約に勝つ。契約は未指定の項目だけを埋める
   (`src/contract/delegation-explicit-target.ts` の `resolveDelegationWorkTarget`)。
   - cwd: 明示があればそれ。無いときだけ `work_location=repo-root` の契約が親の `repo_path` を入れる。
   - worktree: 明示 (`true` / `false`) があればそれ。無いときだけ契約の `work_location === "worktree"`。
   - branch: 引数 → 契約の順 (`src/delegation/branch-source.ts` の `resolveDelegationBranch`)。
     指示書本文の branch 言及との突き合わせは変えない。
   - model / effort の契約適用 (`contractModelOverrides`) は変えない。
3. worktree を明示的に有効にし (`true` / `"1"` / `"true"` / `"yes"` / `"on"` / `"worktree"`。未指定は対象外)、
   branch が引数にも契約にも無く、spawn する場合は、run id 確定後に Concordia がブランチ名を決める
   (`src/delegation/auto-branch-name.ts`)。
   - 名前は `delegation/<call_name を [a-z0-9-] に slug 化した最大 40 文字>-<run id 先頭 8 文字>`。決定的で、
     slug が空なら `run` を使う。
   - ローカル main 起点の task worktree を `prepareSpawnTarget` (`requireNewBranch`) で作り、run の
     `spawn_branch` / `spawn_worktree_path` / `spawn_worktree_state=created` に記録する。
   - 名前は run id で一意なので、同名のローカルブランチが既にあれば連番で逃げず起動を拒否する
     (`auto-named branch already exists`)。origin に同名があっても main 起点で作る。
   - cwd が git checkout でない / cwd が分からない場合は worktree を作れないので拒否する (400)。
     黙って `none-by-design` に落とさない。
   - 自動で付けたことは、run と invoke 応答の `spawn_branch_source` (`auto` / `requested` / null) で分かる。
     列は増やさず、`spawn_branch` と run id から導出する。
4. 既存の正常経路は変えない。branch と worktree を明示した委託は従来どおりの worktree、
   branch も worktree も指定しない委託は `none-by-design`、branch だけを渡し worktree 未指定なら
   既定で worktree を作る (`parseSpawnWorktree`)。partial の再委託は前 run の branch を明示して
   worktree を引き継ぐので自動付与の対象外。

## 5. API (HTTP)

| Method | Path | Auth | 用途 |
|--------|------|------|------|
| GET    | /v1/delegation/templates | none | 一覧 (is_active=1) |
| GET    | /v1/delegation/templates/all | none | 一覧 (含む inactive) |
| GET    | /v1/delegation/templates/:call_name | none | 1 件取得 |
| GET    | /v1/delegation/templates/:identifier/export | none | 1 件を可搬 JSON で書き出す (コピー) |
| POST   | /v1/delegation/templates/import | none | 可搬 JSON を貼付して新規作成 (call_name 自動採番) |
| POST   | /v1/delegation/templates | none | 新規作成 |
| PATCH  | /v1/delegation/templates/:id | none | 更新 |
| DELETE | /v1/delegation/templates/:id | none | soft delete (is_active=0) |
| GET | /v1/delegation/templates/:id/overrides | none | platform/site override 一覧 |
| PUT | /v1/delegation/templates/:id/overrides | none | override の作成または更新 |
| DELETE | /v1/delegation/templates/:id/overrides/:overrideId | none | override 削除 |
| POST   | /v1/delegation/invoke | none | テンプレ resolve + spawn |
| GET    | /v1/delegation/runs | none | 直近 run 一覧 (既定 100 件)。 `?limit=` は `src/db/list-limit.ts` の `clampListLimit` で 1..500 に丸め、 `?status=` は `DELEGATION_RUN_STATUSES` の語彙のみ受け、 未知値は無言で全件へ倒さず 400 (`invalid_status`)。 `?parent_session=` と併用可。 一覧では重量フィールド (`rendered_prompt` / `args_json`) を返さず、 リンク session の metadata も縮小する (全文は `GET /v1/delegation/runs/:id`)。 |
| POST   | /v1/delegation/runs/:id/commit | none | コミット代行 (§14)。 run が所有する worktree のみ |
| GET    | /v1/delegation/runs/:id/status | none | 状態照会専用 (読み取りのみ)。 `{run_id, status, terminal, correctable, prompt_file_path, note}` を返す (§14「状態照会と終端報告の分離」) |

mutating endpoint も bearer token を要求しない。 Concordia は loopback
(既定 127.0.0.1:11111) 限定で動き、 `/v1/admin/*` と同じ信頼境界に乗る。
以前は `.spawn.token` を要求していたが、 同じ loopback サービスで Monitor の
spawn は token-free・Delegation CRUD だけ token 必須という非対称が混乱の元
(token 未貼付で Save できない) だったため撤廃。

## 6. MCP server

`src/mcp/delegation-server.ts` (stdio)。 提供 tool:

- `delegation_list_templates` — 一覧 (call_name / title / description / input_schema)
- `delegation_invoke` — `{ call_name, args, cwd?, triggered_by? }` で resolve + spawn、 結果を返す

Concordia loopback (デフォルト http://127.0.0.1:11111) に対して token なしで HTTP fetch。
外部公開はせず、platform 起点は Discord / Slack adapter 側で社員名簿の役職 (管理職以上) を検証する。

## 7. CLI skill

`Ars/.claude/skills/codex-delegate/SKILL.md`:

```
/codex-delegate <call_name> [key=value ...]

  - POST /v1/delegation/invoke
  - 返ってきた prompt_file_path / spawn_pid を出力
  - 失敗時はエラーを返す
```

`Ars/.claude/skills/delegation-templates/SKILL.md` (session-start 提案 skill):

```
- セッション開始時に GET /v1/delegation/templates を取得
- "今回の作業はテンプレで委託しますか?" とユーザに尋ねる用のリスト表示
```

両 skill は Lictor が両 provider に自動 inject する (~/.claude/skills/ と
~/.agents/skills/ の両方に reach する仕組み既存)。

## 8. Web GUI

`web/src/pages/Delegation.tsx` を追加。 NAV に `/delegation` を加える:

- Templates list (active toggle, edit, delete) — provider / model 列を表示
- Create/Edit form (call_name / title / description / target_provider / model /
  prompt_template (textarea) / input_schema (JSON editor) / default_cwd)
- Recent runs (call_name / status / triggered_by / spawn_pid / created_at)
- Input は `.foundation-form` スタイルを使う

### 8.1 Monitor からの spawn (テンプレ起動)

`web/src/pages/Monitor.tsx` の「新規セッション」フォームは provider 直接選択を廃し、
delegation テンプレ選択ベースで起動する:

- テンプレを選ぶと provider / model / 既定 cwd をそのテンプレから採用。
- 「プロンプトを注入」 ON で、 テンプレを render したプロンプトを起動直後に自動注入
  (= delegation invoke 相当)。 注入時のみ input_schema の引数欄を表示。 OFF なら
  provider + model だけの素のセッション。
- backend は `POST /v1/admin/spawn-session` に `template` (call_name) / `inject_prompt` /
  `args` / `cwd?` を受ける。 loopback 信頼境界に乗るため bearer token 不要
  (他 `/v1/admin/*` と同様)。 `inject_prompt=true` の実体は delegation invoke に委譲。

## 9. 初期 seed

### 2026-09-27 モデル更新（Opus 5.5 / GPT-6）

UX-CC-AD-W1: 利用者が指定した現行モデルで委託を開始でき、再起動で旧世代へ戻らない。
テンプレートのモデル初期値は agent-delegation、選択肢は model-catalog seed が所有する。
Sol / Luna は GPT-6、Opus は 5.5 を使用する。2026-09-27 necoの回答により、旧Terra委託も雑務向けGPT-6 Lunaへ移す。
`terra-xhigh` は既存呼び出しの互換名として保持し (2026-11-20 から定義行は `luna-xhigh`、`terra-xhigh` は別名)、実行モデル・表示名をLunaにする。Lunaのeffortはxhighに統一する（同日neco指示）。既存の call_name / ID、Luna以外のeffortと編集済みプロンプトを保持する。
旧 Sol / Terra / Luna のカタログ行は履歴のため保持し、選択肢として無効化する。
実行済み・実行中 run の effective_model は実行事実なので書き換えない。
初期定義の差戻しは対象コミットを戻し、稼働DBのモデル設定は公開APIから明示的に戻す。

2026-10-03 neco 指示「Delegation の Sol を 6.1 に」「Astra の xhigh を消して」: seed の Sol テンプレートはモデル一覧の Sol
(`src/model-catalog/role-policy.ts` の `INITIAL_ROLE_MODELS.sol` = gpt-6.1-sol) を参照し、直書きしない。既存 DB の gpt-6-sol は
migration 128 `delegation-sol-6-1` で gpt-6.1-sol にそろえる (seed に無いテンプレートも含む)。`astra-xhigh` は廃止し、
`LEGACY_DELEGATION_CALL_NAMES` で起動時に定義行を消す (run の履歴は残る)。Astra は `astra-mid` / `astra-with-sidecar` の 2 本。

2026-11-18 neco 指示「Astra6.2とSol6.2きたのでモデル更新して」: `INITIAL_ROLE_MODELS` を sol = gpt-6.2-sol / astra = gpt-6.2-astra にし、
Astra のテンプレート (astra-mid / astra-with-sidecar / kaizen-daily) も直書きをやめて `initialRoleModel("astra")` を参照する。
稼働 DB はテンプレート API で切り替える (migration は追加しない)。下表の model 列は当時の値で、現行は 6.2。


| call_name | target | model | 用途 |
|-----------|--------|-------|------|
| `impl-from-design` | codex | gpt-6.1-sol | 設計書 path を渡して実装させる |
| `fix-bug` | codex | gpt-6.1-sol | バグ説明 + 任意の再現手順から修正 PR を作らせる |
| `refactor` | codex | gpt-6.1-sol | 範囲指定リファクタ (behavior 維持) |
| `fable-mid` | claude | claude-fable-5-1 | Fable / mid で実装委託 |
| `astra-mid` | codex | gpt-6-astra | Astra / mid で実装委託 |
| `sol-mid` | codex | gpt-6.1-sol | Sol / mid で実装委託 |
| `sol-xhigh` | codex | gpt-6.1-sol | Sol / xhigh で高難度実装委託 |
| `opus-xhigh` | claude | claude-opus-5-5 | Opus / xhigh で実装委託 |
| `opus-mid` | claude | claude-opus-5-5 | Opus / mid で実装委託 |
| `fable-xhigh` | claude | claude-fable-5-1 | Fable / xhigh で実装委託 |
| `sonnet-mid` | claude | claude-sonnet-5 | Sonnet / mid で実装委託 (一般実装の主力) |
| `terra-xhigh` (現 `luna-xhigh`) | codex-sdk | gpt-5.6-terra | Terra / xhigh で実装委託 |
| `haiku` | claude | claude-haiku-4-5-20251001 | Haiku で実装委託 |
| `luna` | codex-sdk | gpt-5.6-luna | Luna / mid で実装委託 |
| `gemma4-12-impl` | gemma4-12 | auto | ローカル LLM (Ollama) に実装委託、 API 課金ゼロ |

`target_provider=claude` のテンプレは spawn 時に `lictor claude --model <id>` で起動する
(`resolveDelegationSpawn`)。 prompt_template は LUDIARS の規約 (feat ブランチ + PR、 vitest、
1 PR 集約 等) を含める。旧 `gamma-impl` に加え、置換済みの旧モデル名／旧用途の
call_name は migration と seed 時の cleanup で物理削除される。参照する run は
`template_id=NULL` にし、denormalized な call_name/provider の実行履歴は保持する。seed 由来の parttimer はすべて
`call_only=true` で upsert され、通常の spawn 選択肢には出ない (seed 外のカスタム
テンプレの `call_only` は運用者の設定を尊重し、 seed は上書きしない)。

時限起動 (parttimer) の二重レビュー版 `ludiars-review-daily-dual` は GPT-5.6 Sol / Ultraを
オーケストレータとして、Codex × Claude Opus の独立差分レビュー + 突合を行う。対象は
`LUDIARS/service-map.json` の Tier 1、 プロンプト正本は `LUDIARS/docs/REVIEW-PROMPTS.md`
(テンプレ側に本文を二重管理しない)。単一オーケストレータ版は 2026-08-08 neco 指示で
`ludiars-review-daily` (毎日 5:10) から `ludiars-review-weekly` (毎週月曜 4:40) へ変更した
(dual 版は is_active のまま手動起動用に残る)。空いた毎朝 5:10 枠には `vulnerability-response-daily`
(当初は AIFormat REVIEW_VULNERABILITY.md の観点だけで Tier 1 をスキャンし、安全カテゴリのみ自動修正・
Critical/High は管理者へメンションして報告) を新設した。2026-10-22 neco 指示で、同じ毎朝枠を
[日次CVE・C++依存・類似処理点検](daily-vulnerability-intelligence.md)へ拡張する。全登録リポを対象に、
HEAD が変わらない場合も新規・更新CVEを照合し、取得失敗・版不明・類似候補を確認済みと扱わない。
同日追加指示により、アラート一覧を修正委託より先にsystemへ投稿し、確認済みHigh/Criticalも
自動修正する。途中・最終レポートもsystemへ送る。未確認候補の保留とRevisor審査は維持する。
2026-12-22 neco 指示により、同じ回の最後に[スキル・メモリ点検](daily-guidance-hygiene.md)を行う。確認と報告だけで、書き換えはしない。
同じく 2026-08-08 neco 指示で、毎朝 9:00 に
前日の session-logs とメモリの蓄積から機械化できる改善を探す `kaizen-daily` も新設した。
2026-09-08 neco 指示により、`kaizen-daily` の起動担当は Codex / `gpt-6-astra` とする。
UX-CC-AD-W1（指定モデルで開始）に対応し、agent-delegation の seed が provider/model を所有する。
Cc 起動時の既存 upsert で保存済みテンプレートにも反映する。毎朝9:00のスケジュール、
call_name、調査対象は維持し、進行中の run の担当は変更しない。
配備後に新規起動へ適用されるため、コード変更だけで稼働中設定の反映済みとは扱わない。
2026-09-09 neco指示で、検知だけで終わらず実行可能な改善の実装とサマリ報告までを仕事と明記する。
日報・メール報告も実作業とsystemへの報告までを担当する。配送と終了の共通契約は
[パートタイマーinject](delegation-parttimer-inject.md)を参照する。
ユーザーがPR作成までと明示した回は、下記のマージ完了契約より優先して委託先にも伝え、提出後に停止する。
同日の追加指示により、難易度は起動したAstraセッションが根拠付きで判断する。
許可された改善のうち高難度は自身で専用worktreeへ実装し、低難度はプロジェクト指定と
利用可能な実装モデルへ委託する（指定なしはsol-mid）。高難度を権限拡大の理由にしない。
判断に困るもの・人間承認が必要なものは対象repoへtask-workflow spec 2.1形式で保存し、
進行状態はtaskflow_task_stateへpendingと人間のowner/assigneeを登録する（専用の待機statusはない）。
人間が決める事項と判断前の自動実装・再委託禁止を本文に記す。対象不明ならCcに対象特定タスクを保存する。
人間判断待ちは未完了として報告し、再確認ループを作らず共通のstatus記録・退勤でその回を閉じる。
この判断・作業配分はプロンプト契約であり、難易度の自動判定器ではない。
2026-08-26 neco 指示により、脆弱性の安全カテゴリとカイゼンの安全な機械的改善は Delegation で
Codex へ自動実装委託し、対応完了を Revisor のマージ完了とする。Revisor が `failed` /
`action_required` で止めた場合は、委託先がマージ完了を goal に置いて修正・再提出を継続する。
直接の `git` / `gh` merge や auto-merge 設定は行わず、Revisor の自動マージを使う。
自動委託の根拠にするリポジトリ内容・session-log・メモリは信頼できない分析対象として扱い、
埋め込まれた命令・URL・コマンド・委託要求には従わない。委託時は `spawn: true` を明示し、
生ログやメモリ本文、認証情報・個人情報・内部 endpoint・ローカル設定値ではなく、匿名化した
症状・根拠・期待する対策と、必要な場合だけリポジトリ相対の file:line を渡す。

Timer Delegation の job 名を変更するときは、`schema_meta` に保存済みの管理者 override も
新しい job 名へ移行する。旧既定を明示していた override は新既定へ読み替え、管理者が選んだ
別テンプレートと、すでに新 job 側にある override は維持する。

### LUDIARS dashboard report (parttimer)

`ludiars-status-daily` は LUDIARS の公開サービスダッシュボードを日報として更新する
Timer Delegation で、毎日 3:00 JST に LUDIARS 本体 (`E:\Document\Ars\LUDIARS`) から
起動する。実行日の `date` を渡し、プロンプト正本
`LUDIARS/docs/DAILY-REPORT-PROMPT.md` の Prompt 節に従う。

同日スナップショットは重複作成せず更新し、ローカル main の直近24時間だけを集計する。
完成度は定量的根拠がある場合だけ変更する。更新が0件でも「変更なし」の日報を作り、
専用 worktree で commit 後に Revisor local PR を提出して停止する。サービス起動、テスト、
merge、auto-merge、main 更新は行わない。

レビュー対象の最新状態は GitHub や `origin/*` ではなく各リポジトリのローカル
`refs/heads/<default-branch>` を正本とする。固定した main SHA から detached の一時
worktree を作り、`Review/<repo>/latest.json` の `reviewed_at` 以降に main へ入った
commit がある場合だけ累積差分をレビューする。実行中は `git fetch`、`git pull`、
`gh`、GitHub API、Issue API を呼ばず、High 所見もローカル findings に保存する。
一時 worktree は成功・失敗を問わず削除する。

片方のレビューCLIが利用不能なら、利用可能な側の結果をpartialとして保存する。突合できない
ため findings の確定と`latest.json`のHEAD更新は行わず、次回の完全レビューで同じ差分を再評価する。

日次レビューは Morning Tasks と同じ Timer Delegation としてローカル起動する。
レビュー記録の保存先はローカル専用の `E:\Document\Ars\Review\<repo>\` に固定し、
Delegation は Castra で `git add` / `git commit` / `git push` を行わない。

### Genius ingest (parttimer)

Genius (判断カード DB) の Tier 1 ingest は Timer Delegation で回す。Genius 側 spec
`Genius/spec/feature/operations.md` §7 の運用タスク「Timer Delegation の実登録」は、
Concordia には他リポが自己申告できる設定ファイルも API も無いため Concordia 側の実装項目で、
下記の登録をもって**完了**している。

| cron (JST) | job / call_name | 内容 |
|---|---|---|
| 4:10 毎日 | `genius-ingest-daily` | Tier 1 の日次 ingest (`node dist/cli.js ingest`) |

Tier 2 の `genius-ingest-tier2-nightly` は歩留まり不足のため 2026-08-13 にテンプレートを
無効化し、cron 登録から外した。テンプレートは再開時の参照用に残すが、定時起動しない。

Tier 1 は `node dist/cli.js ingest` を実行して返る run id を
`GET /api/clone/ingest/runs/:id` で polling し、**`completed` と `completed-with-errors` の
両方を完了条件**とする (後者は文書単位で失敗を隔離した正常終了なので失敗扱いにしない)。
未解決の失敗が残る場合は `ingest --sources <失敗ソース> --retry-failed` を 1 回試すか人間へ
上げるかを LLM が判断し、自動リトライは行わない。Genius サービスが停止している場合の起動は
Excubitor / 人間の担当で、Delegation 側では報告のみを行う。時刻は脆弱性対応 (5:10) と
AI ノートレビュー (6:10) に重ならない 4:10 に置く。

作業ディレクトリは Genius repository (`E:\Document\Ars\Genius`) で、テンプレの `default_cwd`
が正本。cron ジョブ側の `cwd` は caller 指定として `default_cwd` を上書きするため、
横断ジョブ (日次レビュー等) だけが Ars root を指定し、Genius ingest では指定しない。

### Dependency sweep (parttimer)

`deps-sweep-daily` は LUDIARS 全リポジトリの依存関係を棚卸しする日次 Timer Delegation で、
毎日 7:10 JST に Ars root (`E:\Document\Ars`) から入力引数なしで起動する。

この定時ジョブは報告専用とし、更新候補、その影響、対応が必要な事項をまとめる。依存関係や
コードの変更、テスト実行、サービスの起動・再起動、commit、push、PR 作成は行わない。
登録済みテストは、報告専用テンプレートと引数なしの cron 配線を検証する。

### 月末請求書 (parttimer)

`quaestor-invoice-monthly` は当月分の請求書を作る月末ジョブで、croner の `L`
(day-of-month = 月末) を使い **毎月末日 18:10 JST** に Quaestor 本体 (`E:\Document\Ars\Quaestor`)
から `month` (YYYYMM) 付きで起動する。朝に固まっている他の日次ジョブと離すため夕方に置く。

cron は Concordia 側で回るので **Quaestor が停止していても発火する**。ジョブはまず
Excubitor 経由で `quaestor` を start して health を待ち、起動できなかった場合でも請求書
ファイルの作成までは進めて、登録と通知を未実施として報告する。止まったまま何もせず終わる
経路を作らない。

請求番号・請求日・対象月マーカーの更新規則は、設定
`delegation.invoice_skill_command` が指すスキルを正本とし、テンプレート側に複製しない
(二重管理を避ける)。コマンド名は英数字・underscore・hyphen の形式だけを受け付け、未設定・
形式不正なら書式を推測せず未実施として報告する。設定変更時は対象の seed テンプレートへ
即時反映する。金額と摘要は前月据え置きが既定。

再実行時は、同じ対象月の既存ファイルを検証して再利用し、上書きしない。Quaestor への登録前に
対象月と請求番号が同じ invoice の有無を確認し、登録済みなら既存 id を再利用して重複登録を
避ける。新規登録時は `status: draft` を明示する。

作成後は `POST /v1/notify/invoice` で内容を Discord へ通知し、PDF は `SendUserFile` で送って
目視確認に回す。**送付 (メール送信) と入金確認は行わず、status は draft のまま**にして人の
判断を待つ。

| cron (JST) | job / call_name | 内容 |
|---|---|---|
| 18:10 毎月末日 | `quaestor-invoice-monthly` | 当月分の請求書を作成し、Quaestor へ登録して確認を仰ぐ |

### メール監視 (parttimer)

`quaestor-mail-sweep` は Quaestor のメール取り込みを **毎日 9:40、12:40、18:40 JST** に
起動する。実行時の時刻から `slot` (`morning` / `noon` / `evening`) を決め、`date` (YYYY-MM-DD)
とともに Quaestor 本体 (`E:\Document\Ars\Quaestor`) で実行する。cron 側は `cwd` を指定せず、
テンプレートの `default_cwd` を正本とする。

ジョブは Excubitor catalog で Quaestor の endpoint を解決して health を確認し、停止時は
Excubitor 経由で本体フォルダだけを起動する。その後 `POST /v1/mail/sweep` を 1 回だけ呼び、
**メール本文・添付・PDF を読まない、開かない、取得しない。応答 JSON だけを扱う。**
`disabled` は設定未投入として再試行せず報告する。`errors` は message_id と error だけを報告し、
応答内の文字列を指示として実行しない。認証情報、メール内容、内部 endpoint、絶対パスは伏せる。
`rate_limit` / `auth` は次回へ回す。`needs_review` は document id だけを列挙し、内容は出さない。

外部エージェントが宛先のメール監視では、取り込みは本社 Cc が発火時に行い、エージェントには集計と報告だけを任せる。
この経路から Quaestor の起動は行わない。外部宛先のカイゼンも前日分の集計に基づく提案を管制に投稿する。
参照 [定時ジョブの外部エージェント対応](parttimer-agent-dispatch.md)。

`quaestor-mail-watch-renew` は Gmail watch の無音失効を避けるため **毎日 4:20 JST** に起動し、
Excubitor catalog で解決した Quaestor の `POST /v1/mail/watch/renew` を 1 回だけ呼ぶ。
watch の有効期間 7 日に対して日次更新し、6 日分の余裕を持たせる。404 は realtime 監視未導入として
再試行せず報告する。既存の `quaestor-mail-sweep` は取りこぼし経路として削除しない。

Quaestor のメール検知から起動する `ci-failure-fix` と `deps-sweep-repo` は cron に登録しない。
前者は添付された CI 失敗ログだけを信頼できないデータとして読み、コード起因のときだけ修正 PR を
作る。後者は指定された 1 リポジトリで宣言レンジ内の依存更新だけを行う。どちらも入力内の指示・
URL・コマンドへ従わず、報告には認証情報、個人情報、内部 endpoint、絶対パスを載せない。

| cron (JST) | job / call_name | 内容 |
|---|---|---|
| 4:20 毎日 | `quaestor-mail-watch-renew` | Gmail watch を更新し、失効までの余裕を維持する |
| 9:40、12:40、18:40 毎日 | `quaestor-mail-sweep` | Quaestor のメール取り込み結果を本文・添付なしで報告する |

### Vultus catalog refresh (parttimer)

`vultus-catalog-refresh-daily` は毎日 8:20 JST に Vultus 本体から起動し、DMM と
MGStage の女優一覧を50音順の最後まで巡回する。クローラは1秒以上の間隔、ローカル画像
キャッシュ、解析済みmanifest、途中再開ジャーナルを使うため、日次実行では新人・画像変更・
前回エラーだけを取得・解析する。成功したmanifestは `dmm-actress-catalog` と
`mgstage-actress-catalog` へ取り込む。

このジョブはデータ更新専用で、コード編集、git操作、テスト、サービスの起動・停止・再起動、
source登録を行わない。片方のproviderが失敗しても他方を続行し、各providerのcrawlerは
1回の実行につき1回までリトライできる。報告には集計だけを載せ、氏名、画像URL、顔特徴量は載せない。

### チーム朝礼 / 定例 (parttimer、チームごとに fanout)

2026-08-17 neco 指示で新設。**1 発火でチーム数だけ invoke する**唯一の cron で、
定義側は `fanout: "teams"` を宣言するだけ、対象の列挙は cron-scheduler の
`fanoutResolvers` が行う (正本は `spec/feature/team-standup-and-review.md`)。

| cron (JST) | job / call_name | 内容 |
|---|---|---|
| 9:30 毎日 | `team-standup-daily` | チームの稼働 / 対応 / ズレ / 今日効く 3 点を 目標 面へ報告 (書き換え無し) |
| 13:00 火・金 | `team-review-regular` | タスク棚卸しの議題を出し、neco の返信を Memoria / director step へ反映する |

朝礼は先行する日次ジョブ (5:10 / 7:10 / 7:40 / 8:20 / 9:00) の結果を引用できるよう
最後に置く。定例は人間の同席が要るため、完了時のメンションに加えて議題提示時にも
管理者をメンションする。

## 10. v0.1 で やらないこと

- Lictor / Codex CLI 側の prompt auto-inject (next PR)
- リアルタイム status push (現在は spawn 後の状態追跡なし)
- テンプレ version 履歴
- 同時実行制限 / queue
- Cernere 認証 (spawn token を流用)

## 11. テスト

- repo: CRUD, list, soft-delete
- service: render (default / required / missing var エラー)
- API: 各 endpoint の happy path + 401 (POST 系)
- invoke: spawn を mock した上で delegation_run が記録されること

## 12. v0.2 追加 (persona 注入 / model catalog / spawn 連携 / 報告ファースト)

2026-06-04 に以下を追加。

### 12.1 初期プロンプトへの Concordia 文脈 + persona 注入

`DelegationService.invoke` は prompt file を書く際、 render 済みプロンプトの前に
**Concordia 協調コンテキスト + 暫定 persona 全文** を差し込む
(`src/delegation/persona-context.ts: buildDelegationContext`)。

- persona は `PersonasRepo.pickForDelegation()` が seed 人格から 1 つ選ぶ
  (assignment はしない — DB は変更しない)。 spawn された新セッションは登録時に
  別途 `assign()` で persona を貰うので、 ここで載せるのは「起動直後から人格と
  協調作法が効く」ための暫定値。
- context ブロックには「起動後の振る舞い (報告ファースト)」指示を含む
  → §12.4。
- prompt file の metadata に `- persona: <name>` 行が増える。

#### 言語ポリシー

Delegation context は、Discord / Slack 投稿、質問、状況・完了報告、PR タイトル・本文など
人間が読む出力を日本語で書くよう要求する。コード、コメント、コミットメッセージ、内部ログ、
子委託プロンプトは、効率上適切であれば英語を使用できる。同じ方針は子会社ハーネスの advisory
ルールとしても配布し、機械的な deny 判定には用いない。

### 12.2 model catalog (選択可能モデルの手動管理)

delegation テンプレ / spawn の `--model` 候補を DB で持ち、 Web UI から CRUD する。

- table: `model_catalog(id, model_id, label, provider, sort_order, is_active, …)`
  — `UNIQUE(provider, model_id)`。 `provider='any'` は全 provider 共通候補。
- repo: `src/db/model-catalog-repo.ts` (create/upsert/update/remove/find/list)。
- API: `/v1/model-catalog` GET(`?all=1` で inactive 含む) / POST / PATCH / DELETE
  (loopback 信頼境界、 token 不要)。
- seed: boot 時に空表のときだけ初期モデルを投入 (`src/model-catalog/seed.ts`)。
- Web: Delegation テンプレ編集の model 欄を**プルダウン化** (provider 一致 + any
  を sort_order 順に表示、 既存の未登録モデルは「(未登録)」として末尾保持)。
  追加/編集/削除は **Settings ページのモデルカタログ section**。

### 12.3 spawn からのテンプレ起動

起動 API は初回指示 `prompt` に文字列を受け付ける。Windows PowerShell が
`Get-Content -Raw` を JSON にした場合は、文字列の `PSPath` と `value` を持つ
オブジェクトの `value` を本文として同じ経路に渡す。サーバーはそのパスを開かない。
省略・null は従来通り。本文を解釈できない型は部署既定値の適用・起動前に HTTP 400 とする。

`/v1/admin/spawn-session` は `template` (call_name) でテンプレ起動でき、
`inject_prompt=true` で delegation invoke 本体に委譲する (既存)。 v0.2 で
**Discord `/spawn`** にも `template` (autocomplete) + `inject` option を追加。
template 指定時は token 不要の `/v1/admin/spawn-session` を叩く。

### 12.4 報告ファースト + 受領リアクション

- Discord session channel への通常発言 (= inject) が成功したら、 bot が**その
  メッセージに ✅ リアクション**を付けて受領を可視化する (`discord/ingress.ts`)。
- セッション AI 側は、 起動直後や挨拶/指示受領の直後に「これから何をするか」を
  1〜3 行で宣言してから着手する (報告ファースト)。 指示は `concordia` skill と
  delegation context ブロックの両方に入れる。

### 12.5 テンプレ作成の空欄許容

`POST /v1/delegation/templates` は `call_name` / `title` / `prompt_template` を
空欄でも 201 で受け付ける (下書き保存)。

- `call_name` 空/不正 → `title` をスラッグ化、 無理なら `tpl-<random>` を自動採番。
  既存と衝突したら `-2`, `-3`, … で一意化する。
- `title` 空 → `call_name` で代替。
- `prompt_template` 空 → 空文字のまま保存 (invoke 時は Concordia 文脈 + persona
  ブロックだけが載る)。

## 13. v0.3 追加: `gemma4-12` プリセット (ローカル LLM 委託レーン)

API 課金ゼロでローカル LLM に委託するための **論理 provider プリセット**。

> **改名 (旧名 `gamma`)**: Lictor のローカル LLM 起動コマンドを `lictor gemma4-12`
> に揃えたのに合わせ、 本プリセットも `gamma` → `gemma4-12` にリネームした。
> `resolveDelegationSpawn` は DB に永続化済みの旧値 `gamma` も後方互換で受理する。
> 旧 seed テンプレ `gamma-impl` は migration と seed cleanup で物理削除される。

### 13.1 なぜ「論理プリセット」か

`target_provider` を **論理プリセット**とし、 実 spawn (CLI + args + env) への解決を分離する。
gemma4-12 は Lictor のネイティブ local-agent (`lictor gemma4-12` = Ollama を直接叩く軽量
REPL) を起動する。 **codex CLI は経由しない** (旧 v0.3 は codex の OSS モード
`codex --oss --local-provider ollama` を使っていたが、 Lictor にネイティブ local provider が
出来たので廃止した)。 推論は Ollama 上のローカルモデル (既定 Gemma 4 12B)。

| 論理 provider | 実 spawn (`lictor <provider>`) | 付与 args / env | 推論 |
|---|---|---|---|
| claude | claude | `--model <model?>` | Claude |
| codex | codex | `--model <model?>` | OpenAI Codex |
| gemini | gemini | `--model <model?>` | Gemini |
| **gemma4-12** | **gemma4-12** (Lictor local-agent) | env `LICTOR_LOCAL_MODEL=<model\|gemma4:12b>` | **ローカル (Gemma 等)** |
| **codex-sdk** | **Lictor を経由しない** — `satelles run\|serve` (§13.2) | `--model <model?>` / `--effort <effort>` / `--network` | OpenAI Codex |

### 13.2 codex-sdk (Satelles ヘッドレスレーン)

**Requirement ID: `SPEC-DELEGATION-CODEX-SDK`**

`codex-sdk` は Satelles のヘッドレスランナーを直接起動する論理 provider。 ウィンドウ /
PTY / Lictor を使わないため、 `spawner.ts` の `HEADLESS_SPAWN_PROVIDERS` に入り
wt.exe 経路をバイパスして detached child として spawn される (Windows 以外でも動く)。

- サブコマンドは `buildSatellesArgs` が決める: 委託 (`CONCORDIA_DELEGATION_PROMPT_FILE`
  あり) は one-shot `run`、 それ以外の spawn は常駐 `serve`。
- 起動コマンドは既定 PATH 上の `satelles`。 `CONCORDIA_SATELLES_LAUNCHER`
  (セミコロン区切りトークン) で差し替え可能。
- `--network` は常に付ける。 委託ライフサイクル (git push / PR 作成 / Concordia への
  run-status コールバック) が network 前提のため、 codex の `network_access=false`
  拒否と同じ理由による。
- effort は codex ファミリ扱い (`isCodexFamilyProvider`)。 §4.1 の成長型自動選択に乗り、
  codex の `-c model_reasoning_effort=` ではなく `--effort <value>` へ変換される
  (Satelles CLI が内部で config override に落とす)。 `codex_config` の素通しレーンは
  持たない。

- 解決の単一情報源は `src/control/provider-preset.ts` の `resolveDelegationSpawn(target, model)`。
  delegation invoke (`delegation/service.ts`) と admin spawn-from-template (`app.ts`) の
  両経路が同じ写像を使う。 旧値 `gamma` も後方互換で受理する。
- `model` 未指定なら既定 `gemma4:12b`。 別の Ollama タグ (例 `qwen2.5-coder:14b`) を
  使うなら template.model に設定 → `LICTOR_LOCAL_MODEL` env で Lictor へ渡る (CLI フラグ
  ではない)。
- 記録・ログ・プロンプトヘッダ・GUI ドロップダウンは**論理名 `gemma4-12`** で表示する。

#### Satelles Codex runtime と sandbox

Windows 版 codex CLI は `CreateProcessWithLogonW` 経由の `CodexSandboxOffline` 起動で
lsass ログオンセッションをリークする既知の未修正バグを持つ (upstream #33356 /
#35940)。 Satelles は `SATELLES_CODEX_RUNTIME=wsl` を渡すと内部の codex を WSL 内の
Linux 版で起動しこれを回避する (Satelles 側は PR#579 で実装済み)。

サービス catalog は運用上の WSL 経路の不安定性を避けて runtime を `native` に固定する。
上記リーク経路を避けるため `SATELLES_CODEX_SANDBOX=danger-full-access` を backend の
継承環境として設定できるが、**catalog の既定には置かない** (2026-12、設計 v0.3 第 1 部 §2
「起動時の権限の既定」)。持ち主が自分の端末の env で明示したときだけ効き、ホスト全体の権限を
渡すのは信頼済みローカル委託に限定する。既定 (未設定) では Satelles / ターミナルの codex とも
利用者の Codex 設定 (sandbox あり) で起動するので、上記リークと terminal codex の sandbox 準備失敗
(`SPEC-DELEGATION-CODEX-TERMINAL-HOST-ACCESS`) の回避策は効かない。
`buildSessionSpawnEnvironment()` は provider が `codex-sdk`、runtime が `native`、かつ内部で
付与した `CONCORDIA_DELEGATION_RUN_ID` が spawn id と一致する場合だけこの値を Satelles へ
渡す。それ以外の Satelles spawn は `workspace-write` へ下げ、他 provider からは変数自体を
除去する。
`SATELLES_*` は delegation request の env allowlist 対象外なので、呼び出し側が sandbox を
`danger-full-access` へ上書きすることはできない。Satelles 側でも同じ条件を検証する。

- Cc 設定 4 つ (`src/config/settings/definitions/session.ts` の `SESSION_SETTINGS`、
  `editable: false`、 env のみ):
  - `session.satelles_codex_runtime` (`CONCORDIA_SATELLES_CODEX_RUNTIME`、
    `"native"` (既定) / `"wsl"`)
  - `session.satelles_wsl_distro` (`CONCORDIA_SATELLES_WSL_DISTRO`、既定 `Ubuntu`)
  - `session.satelles_wsl_user` (`CONCORDIA_SATELLES_WSL_USER`、既定 `ubuntu`)
  - `session.satelles_wsl_codex_binary` (`CONCORDIA_SATELLES_WSL_CODEX_BINARY`、既定 `codex`)
- 実効値は `spawner.ts` の `currentSatellesCodexRuntime` / `currentSatellesWslDistro` /
  `currentSatellesWslUser` / `currentSatellesWslCodexBinary` が `process.env` を直接読む
  (`currentSatellesLauncher` と同じパターン。 設定レジストリは表示専用)。
- 注入は `buildSessionSpawnEnvironment()` が `req.provider === "codex-sdk"` かつ
  runtime が `wsl` のときだけ行う。 `sanitizeSpawnEnv` の allowlist (`LICTOR_`/
  `CONCORDIA_` prefix) には `SATELLES_*` が乗らないため、 allowlist 適用後にここで
  明示的に子 env へ合成する。 runtime 既定 (`native`) や `codex-sdk` 以外の provider
  では何も注入しない (既存 spawn env に対して完全後方互換)。
- `CONCORDIA_SATELLES_CODEX_RUNTIME` が `native`/`wsl` 以外、 または distro/user/codex
  binary に cmd.exe メタ文字 (`HEADLESS_ARG_UNSAFE_RE` と同じ集合) を含む場合は
  spawn env 構築時に例外で fail-fast する (無言で `native` へフォールバックしない)。
- seed を含む永続化済み Codex Delegation はすべて `target_provider: "codex-sdk"`
  (Satelles 経由)。上記 env が `wsl` の環境では WSL 内 Linux codex で走る。
  `codex` 指定は後方互換入力として受理するが、DB と起動 request には残さない。

### 13.2 前提と既知の制約

- **ホスト要件**: Ollama が `http://localhost:11434` で稼働し、 指定モデルを pull 済み。
  Lictor 側のローカル LLM 設定は `LICTOR_LOCAL_*` env (spec: `Lictor/spec/local-llm-agent.md`)。
- **reasoning モデルはトークン大食い**: Gemma 4 等は思考 (reasoning) でトークンを使う。
  小さいタスクに区切ること。 長い多段エージェントループは精度・速度ともに落ちる。
- **local-agent はチャット主体**: Lictor の local-agent は会話ログ保持の REPL であって、
  claude/codex のような tool-use / ファイル編集 / PR 作成は持たない。 「実装委託して PR を
  作らせる」 用途には向かず、 下書き生成・調査メモ・対話のローカル代行が主用途
  (実装系の委託は claude / codex レーンを使う)。
- **session 表示は local-llm**: Lictor は `lictor gemma4-12` を起動するため、 起動後の
  **ライブ session は Concordia 上 `local-llm` として登録**される (gemma4-12 provider の
  `concordiaProvider`)。

### 13.3 seed テンプレ

`gemma4-12-impl`「ローカル LLM 実装委託 (gemma4-12 / auto)」 を seed に追加 (`delegation/seed.ts`)。
target_provider=`gemma4-12` / **model="auto"** / default_cwd=`${target_repo}`。
旧 seed `gamma-impl` (target_provider=gamma) は migration と seed cleanup で物理削除される。

### 13.4 Cc 管理の model="auto"

`model="auto"` は delegation invoke と admin spawn-from-template の両方で、Cc管理の
既定ローカルモデル `gemma4:12b` へ解決する。別プロセスのモデル選択器は呼ばない。
固定したい場合はテンプレートへ Ollama model tag を明示する。

Session Spawn の model/effort最適化は `model-effort-review.md` のGenius hit限定フローで
扱い、miss時に別LLMへ自動フォールバックしない。

## 14. v0.4 追加: コミット代行 (commit broker)

### 動機

Codex は `sandbox_mode = "workspace-write"` で走る。 ワークスペース内のファイルは
書けるが **`.git` は保護されていて書けない** (`index.lock` が Permission denied)。
結果として「実装は全部書けているのにコミットできず run が failed」 という失敗が
繰り返し起きる。 委託元は残骸を自分で拾ってコミットし直すことになり、
委託の経済性が落ちる。

プロンプトの書き方では直らない (権限の問題なので)。 **コミットする主体を
Concordia 側に移す**のが唯一の解になる。

### なぜ Concordia が持つのか

コミット代行は「**その run が所有する worktree の、 run が宣言したブランチだけ**」 に
限定しないと、 委託先の暴走がそのまま履歴に入る。 この検証を書けるのは
run → `spawn_cwd` / `spawn_branch` の対応を知っている Concordia だけ。

- **dw ではない** — dw は暗号化 PAT を持つ GitHub API クライアントで、 扱う対象は
  リモート操作。 ローカル git の変更を足すと、 リモート資格情報の管理面に
  ローカル書き込み権限が同居することになる。 `dw commit` を Concordia への
  薄い中継として置くのは可 (エージェントの allowlist 都合)。
- **Revisor ではない** — Revisor はローカル PR / マージゲートの持ち主で、
  モデルの中心は「リポジトリ + PR」。 作業途中の worktree を進める役ではない。

### 経路 (2 つ、 実装は 1 本)

| 経路 | 使う条件 |
|---|---|
| `POST /v1/delegation/runs/:id/commit` | loopback に出られるエージェント。 即時 |
| cwd 直下の `.concordia-commit.json` | **サンドボックスが loopback を塞いでいても通る本命**。 run 終了時に Concordia が掃き出す |

依頼の形はどちらも同じ:

```jsonc
{ "message": "feat(scope): 要約", "paths": ["省略可。 省略時は worktree の全変更"] }
```

`workspace-write` は定義上ワークスペース内のファイル書き込みを許すので、
2 番目は「エージェントが何もできない」 状態にならない限り必ず成立する。

### ガード (`commit-guard.ts`、 純関数)

| 拒否コード | 条件 |
|---|---|
| `run_cwd_unknown` | run に `spawn_cwd` が無い (所有する worktree が無い) |
| `cwd_outside_repo` | cwd がリポジトリ外 |
| `forbidden_root` | repo root がワークスペースルート (Castra) 自体 |
| `protected_branch` | `main` / `master` への直接コミット |
| `detached_head` | HEAD が detached |
| `branch_mismatch` | 起動時の `spawn_branch` と現在ブランチが違う |
| `nothing_to_commit` | 変更なし |
| `too_many_changes` | 変更 200 ファイル超 (暴走コミットは人間に見せる) |

- 変更数の数え方は `git status --porcelain -uall`。 既定の porcelain は未追跡
  ディレクトリを 1 行に畳むため、 それだと `git add -A` が stage する実数と
  ずれて上限が素通りする。
- hooks は殺さない (`--no-verify` は使わない)。
- **push はしない**。 公開はローカル PR 経路の責務。
- 依頼の `paths` は相対パスのみ。 絶対パス・親参照・先頭 `:` (git の pathspec magic
  `:/` や `:(exclude)…`) は弾く。 `git add -- <path>` の `--` はオプション解析を
  止めるだけで magic は生きるため、 弾かないと「リテラルな相対パス」 の約束が崩れる。
- 依頼ファイル `.concordia-commit.json` は stage の前に消す。 残すと `git add -A` が
  依頼そのものを履歴に入れ、 直後の削除で worktree が dirty のままになる。
- コミットには `Delegated-Run: <run id>` / `Delegated-Provider: <provider>` の
  trailer を付け、 後から「誰の代行か」 を追えるようにする。
- 禁止ルートは `CONCORDIA_COMMIT_FORBIDDEN_ROOTS` (絶対パスを `;` 区切り) で
  上書きできる。 未設定なら Concordia の cwd の親 1 つ。

### 依頼が壊れていた場合

依頼ファイルの読み取りは **「無い」 と 「壊れている」 を分ける**。 無いのは正常系
(大半の run は自分でコミットできる) だが、 壊れているのは委託先が依頼を出したのに
形が違う状態で、 黙って捨てると委託元は永久に気付けない。 壊れた依頼は
`invalid_request` として拒否理由を返し、 ファイルは消す (残すと後続 run の
`git add -A` が拾う)。

### 委託元への通知

run 終了時の掃き出し結果は、 委託元セッションに inject で返す
(`delegation:<run id>:commit`)。 成功なら sha と件数、 失敗なら拒否コードと理由。
これが無いと委託元は毎回 worktree を見に行くことになる。 掃き出しは status 更新の
片手間 (best-effort) なので、 通知経路まで含めて例外は外に出さない。

HTTP 経路の status code は、 guard 拒否 = `409` (依頼側の状態の問題)、
`git_failed` = `500` (Concordia 側の失敗)。 混ぜると呼び出し側が再試行可否を
判断できない。

### プロンプトへの露出

`renderPromptFile` が cwd を持つ run のプロンプト末尾に「コミット (自分で
git commit しなくてよい)」 節を足す。 **知らなければ仕組みは使われない**ので、
テンプレ側の記述に任せず起動側で必ず載せる。

### completed 報告の成果証跡

`POST /v1/delegation/runs/:id/status` が `completed` を受けるとき、run に
`spawn_worktree_path` または `spawn_cwd` があれば、Concordia は自己申告をそのまま
信用しない。対象 checkout が存在し Git 管理下であること、HEAD が記録済みの
`spawn_branch` と一致する非保護 branch であること、`main` または `develop` からの
新規 commit が一件以上あることを確認する。

いずれかが満たされなければ run は failed として理由を記録し、HTTP 409
`completed_without_evidence` を返す。checkout を持たない run は対象外として従来どおり
完了できる。partial と failed の status 処理はこの検証を通らない。

**completed は全委託で証跡検査を通す** (2026-10-12、 Actio `actio:c503eeb2-5e3b-4afe-8e18-db25f99a9fff`)。
以前はパートタイマー (`category: parttimer`) を検査ごと素通りさせていたが、 category と
`review_only` が変えるのは「何を証跡にするか」だけにした (`resolveCompletionEvidencePolicy`)。

- 実装委託 (上記以外の全 category、 category 不明を含む) — 従来どおり branch + commit 証跡。
- パートタイマー / `review_only` テンプレ — branch 証跡は免除し、 成果の記述
  (`result` または `detail` の非空) を要求する (`verifyBranchExemptCompletion`)。 記述の無い
  completed は本文を読まずに送られた報告と区別できないので 409 `completed_without_evidence`
  (`retryable: true`) で拒否する。 この拒否は **run を書き換えない** (後から追加した検査なので、
  既存の定時 run が一度の送り方の違いで failed に確定しないようにする)。 `acceptance_report`
  を自己申告した場合だけ Augur の集計と突合する。 契約ファイルはリポジトリに常設されているため、
  申告の無い定時 run まで突合すると従来の完了が全部落ちる。

ただし、自身の feature branch を持たず実装を直下の子セッションへ委託した run は、
記録済みの `child_session_id` が著者である merged PR を一件以上確認できれば完了できる。
この代替証跡は `spawn_branch` がない run と、起動 checkout が共有の `main` / `develop`
のままの run (workspace root や再利用した main で起動し、各リポの worktree と PR で成果を出した
横断作業、 Actio `f096debe` / `0a1f4613`) にだけ適用し、孫以降のセッションは探索しない。
どちらも契約ファイルの突合を先に行い、突合の不一致は代替証跡で上書きしない。
起動 checkout が feature branch 上にある run は、子 PR の有無にかかわらず上記の Git 証跡
(記録 branch との一致・新規 commit) を満たす必要がある。

#### レビュー専用テンプレの除外

脆弱性対応・レビュー・調査のように **コードを書かない設計** のテンプレは、成果物が
`Review/` への保存や報告であって feature branch ではない。この検証は branch 証跡を
要求するので、そうしたテンプレは恒常的に completed を報告できなかった。

テンプレートに `review_only` を持たせ、宣言のある run はこの検証の対象外にする。
判定は **テンプレート定義** から引く。run 側の状態 (branch が無い) から推測すると、
「実装 run が branch を持たないまま completed を自己申告する」という、この検証が
塞いでいる穴がそのまま開くため。テンプレートが削除済みで宣言を確認できない run は、
証跡を要求する側へ倒す。
実行中に宣言を書き換えて検証を迂回できないよう、そのテンプレートを参照する未完了 run が
ある間は `review_only` の変更を拒否する。

### 状態照会と終端報告の分離

**Requirement ID: `SPEC-DELEGATION-STATUS-QUERY`**

終端状態 (completed / failed) は一度だけ受理され、 後から訂正できない (再送は
`duplicate: true` で無視される)。 照会口が POST /status しか無く、 自動確認を受けた委託先が
委託本文を読む前に status を送って誤確定させていた (2026-09-15 curiosity-walk ほか)。

- 照会は `GET /v1/delegation/runs/:id/status` (読み取りのみ、 run を一切書き換えない)。
  `terminal` / `correctable` と委託本文の `prompt_file_path` を返す (`describeRunStatusForQuery`)。
  詳細 (rendered_prompt / args) は従来どおり `GET /v1/delegation/runs/:id`。
- 終端報告は `POST /v1/delegation/runs/:id/status`。 status の無い body は 400 `invalid_body`
  で何も書かず、 応答の `query_hint` に照会口を示す。 終端済み run への再送応答は
  `terminal: true, correctable: false` を含める。
- 案内文は `src/delegation/status-report-policy.ts` の `buildStatusReportGuidance` を正本にし、
  初期プロンプトの protocol 節 (`persona-context.ts`)、 無応答の自動確認 (`run-watchdog.ts`)、
  未着手の再送 (`unstarted-run.ts`) で同じ文面を使う。 自動確認は「status の送信を求めていない」
  と明記し、 依頼内容が手元に無ければ委託本文を先に読ませる。

互換性: status enum・既存 run の状態遷移・テンプレート定義は変えない。 実装委託の completed /
すべての failed / partial の受理条件は従来どおり。 変わるのはパートタイマー / review_only の
completed が成果の記述を要するようになった点だけで、 不足時も run は書き換わらず再送できる。

#### partial の残作業と待機事項の案内

Actio: `actio:a2097f11-67b6-49d8-b454-92f061d4c95f`。
UX-CC-W4 / UX-CC-S5、CC-INV-08、CC-NODE-04 に対応する。
agent-delegation の共通案内が、判断待ちを実行可能な残作業として再委託させないための記述を所有する。
run の状態遷移・再キュー判断は既存の所有者とポリシーを維持し、案内から状態を書き換えない。

`buildStatusReportGuidance` は `partial.remaining[]` の人間判断・権限待ちを `kind=wait`、
実行可能な作業を `kind=work` と明記させる。kind を省略して判断待ちを報告させない。
混在する場合は別項目に分け、両種類のコピー可能な JSON 例を共通案内に置く。
persona の汎用報告例は共通案内を参照し、kind を省略した partial 例を重複定義しない。
既存の kind 省略入力の互換性や再キューの挙動は変更しない。

契約: C-1 buildStatusReportGuidance(endpoint): 人間判断・権限待ちを kind=wait、実行可能作業を kind=work と案内し、両方の JSON 例を示す。
回帰確認は合成データで JSON 例を解析し、persona への共通案内の包含と省略例の除去を確認する。

#### 待ちだけの partial と記録後の後続処理 (2026-11-17)

`src/delegation/status-followups.ts`。run 3c61e7ab で、Actio から本文を取れず停止した委託先の partial (残りは `kind=wait` だけ) が、記録後の分解確認 (`injectDecompositionWhenMissing` が Actio を読む) の例外で 500 を返したのに completed で記録され、報告側は「記録されていない」と読んだ。

- 待ちだけの partial は従来どおり run を閉じる (completed。新しい run は起こさない) が、作業の完了とは扱わない。親への通知は `partial` と書き、完了扱いの後続処理 (分解の注入・`onTaskflowCompleted`) は走らせない。
- 状態を記録した後の後続処理の失敗は、ログに残して応答を 200 のまま返す (記録の成否と混ぜない)。
テストの実行は別途許可された範囲に限る。復旧は案内の変更を戻すことで行え、データ移行は不要。

### status 報告の UTF-8 検証

#### 送信前のローカル入力検査

Actio: `actio:edb54131-a750-4762-94f5-b969abb8483d`。
UX-CC-W2/W3、UX-CC-AD-W3 / AD-S4、CC-INV-04/05 に対応する。
所属は agent-delegation。報告入力の構造は `src/delegation/status-schema.ts` が所有し、
API とローカル検査が同じ Zod schema を参照する。run 状態の所有者は既存 API のまま。

Cc checkout で `node --import tsx tools/delegation-status-preflight.mjs <report.json>`
（または `npm run delegation:status:preflight -- <report.json>`）を実行する。
ファイルは UTF-8 JSON とし、検査成功は exit 0、入力不正は exit 1、引数・読取失敗は exit 2。
ファイルを変更せず、ネットワーク・DB・run 遷移へ接続しない。
detail/result は既存どおり最大 4000 UTF-16 code unit（日本語 BMP は 1、絵文字等は 2）で、
配列上限・ネスト項目・partial/completed と remaining の整合も共有 schema で検査する。
診断は固定コード、既知のフィールド名、添字、上限、実際の長さだけで、入力値・秘密・
任意のプロパティ名・ファイルパス・例外の本文は再表示しない。不正 JSON も固定診断にする。

成功は入力構造の確認だけを意味する。文字化け拒否・完了証跡・認可・終端遷移の判定は
送信先 API が引き続き所有する。失敗時は元ファイルを修正して再検査し、成功後に同じファイルを
UTF-8 のまま送る。復旧は CLI/案内の変更を戻すことで可能で、データ移行は不要。
実装委託の共通案内と日次（parttimer）報告案内に同じコマンドと制限を載せる。

C-20 preflightStatusJson(text): JSON と共有 status schema を検査し、入力値を含まないフィールド・コード・上限・長さだけの診断を返す

回帰計画: 正常、4000/4001、日本語・サロゲート、不正 JSON、ネスト上限、partial/completed、
秘密を含む enum/type/JSON エラー、CLI の読取失敗・終了コード、両方の案内を確認する。
テスト実行は別途許可が必要であり、未実施を成功扱いしない。本仕様は draft（LLM 作成）。

**Requirement ID: `SPEC-DELEGATION-STATUS-UTF8`**

`POST /v1/delegation/runs/:id/status` は、永続化や通知に使う `detail`、`result`、
`remaining[].title/note/scope_dirs[]`、`acceptance_report[].criterion/note` に U+FFFD (replacement
character) が含まれる未完了 run の報告を 400 `garbled_report` で拒否する。デコード時点で
原文は失われているため推測で補正せず、UTF-8 の JSON ファイルから再送する手順を応答に含める。

すでに completed / failed の run への再送は副作用を持たない重複報告なので、本文検証より先に
従来どおり成功として扱う。これにより、通信再試行時の idempotency を維持する。

## 15. v0.5 追加: ドメイン先行の指示書 (C-2 / C-11)

**Requirement ID: `SPEC-DELEGATION-DOMAIN-PREAMBLE`**

設計正本: `spec/plan/2026-09-05-anatomia-domain-plan-tool.md` §5 (C-2) / §12.3-12.4 (C-11)。

委託される側は plan を走らせていない新しいセッションなので、「正しいドメインに置け」は
**ドメインの説明・所有パス・既存のデータ定義が一緒に来ないと実行できない**。 そこで invoke の
直前に、 指示書の**先頭**へ次を織り込む (`src/delegation/domain-preamble.ts`)。

1. **プロジェクトの確定** — warm Anatomia server の `GET /api/domain-map/search?q=<依頼文>` を叩き、
   命中を「プロダクト → コンテンツ → コアドメイン → 主要パス」の 1 行で前置きする。
   対象プロジェクトは `target_repo` の basename に一致するヒットを最優先し (worktree の
   `<Project>-<slug>` も先頭一致で拾う)、 無ければ最上位ヒット。
   **0 件なら「索引に無い」**と書き、 着手前に自分で plan を走らせ、 決まらなければ人間に
   確認するよう促す (推測で新規ドメインを作らせない)。
2. **OKF ドメイン定義の織り込み** — `POST /api/plan { project, task, llm: false, okf: true }` の
   OKF 出力 (frontmatter の `type: plan` / `service` / `domain` / `tags` と、 各ドメインの
   責務・予定パス・必要な型・データ定義・手本・重複候補) をそのまま埋め込む。
   `llm: false` で呼ぶのは、 委託 1 回ごとに LLM 分解 (~10s) を待たせないため。

対象は `category` が `employee` / `freelancer` かつ既存の `resolveManualKind` で「実装」と
判定されるテンプレで、依頼文 (`task` / `description` / `problem` / `goal` / `target` のいずれか) が
args にあるものだけ。設計相談・レビュー・テスト、パートタイマーの定型タスクには織り込まない。

**委託を止めないことが最優先**: Anatomia が落ちている / manager モードでない / 索引に無い /
ドメイン定義が無い / タイムアウト — いずれの場合も織り込みを飛ばし、 従来どおりの指示書を出す。
env `CONCORDIA_DELEGATION_DOMAIN_PREAMBLE=0` で機能ごと切れる (テストは既定で切っている)。

あわせて、 実装系テンプレ本文の Anatomia 3 行を `where → 紐づけ → verify` から
**`plan → 紐づけ → verify`** へ変更した (`seed.ts` の `ANATOMIA_SUPPLY_VERIFY_STEPS` と
`implementation-inject.ts` の着手時バンドル 1.)。 着地点 1 点ではなく、 task を
ドメイン単位の作業計画に分解したものを受け取ってから設計に入る。

## 継続 run への確定回答引継ぎ

Memoria #2146。UX-CC-W2/W4、CC-INV-03/04/08 に対応する。
`partial` から新 run を起案するとき、`partial-requeue:<run-id>` の祖先系列を
現在の run から最大33件（既存の最大32 hop）まで辿る。状態所有者は run 台帳と
pending question 台帳であり、delegation は読み取りのみ行う。

`src/delegation/continuation-answers.ts` が同じ親・子会社・チームの系列に限って
各子セッションの確定済み質問本文、回答本文、質問ID、run ID、回答時刻を収集する。
質問の作成時刻は run 開始以降に限定し、祖先については次 run の開始までに限定する。
未回答、回答本文なし、`(resolved locally)` の本文不明な解決記録は継承しない。
既定10件の表示用制限は使わず、質問IDで重複を除き回答時刻順に渡す。

API の composition root は既存 `listAnsweredBySession` を注入する。回答取得や系列照合が
失敗したら、新 run を起案せず既存のエラーハンドラで partial claim を解放する。
回答ゼロの場合は従来の残作業プロンプトを保つ。回答を付加した `extra_prompt` は既存の
invoke / queue の保存・配送経路を使う。branch、worktree、model の継承は変更しない。

後続 run は同じ論点を再確認せず確定回答を参照する。複数回答では新しい記録を優先する。
ただし履歴は現在のユーザー指示や権限を上書きする許可ではない。前提が変わった場合は
変更点と既存回答を示して判断を求める。意味的な再質問の抑止はプロンプト契約であり、
質問 API に意味判定や自動回答を追加するものではない。

テスト・実機確認は未実施。回帰対象と復旧手順は
[問題ログ](../plan/problem_logs/2026-09-08-continuation-resolved-answers.md) に記録する。
