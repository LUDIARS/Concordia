---
type: feature
title: "Reaction Workflow — リアクション駆動の処理ディスパッチ"
description: "Discord / Slack のリアクション（および単発絵文字投稿）を処理トリガとして解釈し、絵文字→アクション写像に従って headless claude -p 起動または session.inject でワークフローを実行する。安全弁・絵文字写像は管理 API と設定 GUI からリアルタイム変更可能で、dedup と fire-and-forget により記録経路を壊さない。"
service: concordia
domain: chat-platforms
tags:
  - discord
  - slack
  - event-driven
  - delegation
  - injection
  - relay
  - webhook
  - typescript
status: implemented
related:
  - ../setup/config-reference.md
updated: 2026-09-05
---


# Reaction Workflow — リアクション駆動の処理ディスパッチ

> 所属ドメイン: [`chat-platforms`](../domains/chat-platforms.domain.json)

Concordia のセッション面 (Discord の session thread / Slack の専用 session channel) にある
chat メッセージへ付けられた**リアクション**を
「指示」として解釈し、 種類に応じた処理を **LLM (headless `claude -p`) / session.inject** で実行する。

リアクションの**記録**は従来通り `chat_message_reactions` に残る (discord-repo.classifyEmoji →
fine/bad/raw)。 本機能はそれと**独立**に、 リアクションを処理トリガに変換する層を足す。

ランナー本体 `src/platform/reaction-workflow.ts` は **platform 非依存**。Discord / Slack の各 bot が
session 文脈・対象本文 (取得できた場合)・unicode に正規化した絵文字を渡す（§4）。

## 1. 絵文字 → スキル 写像

RWF の写像は **「絵文字 → Castra のスキル」の一本**に揃えてある
(設計 `spec/plan/2026-09-05-anatomia-domain-plan-tool.md` §10〜§11)。
プロンプト本文は Cc のコードではなく **Castra のスキル**が持ち、Cc 側は
「どの絵文字がどのスキルを、どの mode / model / cwd で呼ぶか」だけを持つ。

| 絵文字 | 意味 | スキル | WorkflowAction | 実行手段 | model |
|---|---|---|---|---|---|
| 🧠 | コンテキスト残量 | `context-report` | `context` | Cc read model が先。無い構成でだけ session へ inject | opus |
| 🏗️ 🏗 | そのまま実装着手 (2026-09-29 に 👍 🆗 から移動) | `impl` | `start-impl` | active へ inject / 非 active は headless | — |
| (既定なし) | 残作業を洗い出して報告 (🫶 と対)。🙏 は PowerShell 実行へ移ったので、使う場合は絵文字上書きで割り当てる | `remaining-enumerate` | `enumerate-remaining` | active へ inject / 非 active は headless | sonnet |
| 🫶 😴 ✨ | 残作業を**重複回避で** Memoria に登録 | `memoria-record` | `memoria-remaining` | headless (cwd = Memoria) | sonnet |
| 📲 🆙 👆 | 状況どう? → 現在の作業状況を報告 | `pulse` | `status-check` | active へ inject / 非 active は headless | sonnet |
| 😄 😀 😃 😊 🙂 😁 | 良い動き | `repo-memory-good` | `repo-memory-good` | headless (cwd = 当該リポ) | haiku |
| 😡 💢 👿 😠 | 良くない → **作業を即中断して反省** | `repo-memory-bad` | `repo-memory-bad` | active へ inject / 非 active は headless | haiku |
| 👀 👁️ 👁 📓 ✏️ ✏ | メッセージをメモに残す | `memoria-note` | `memoria-note` | headless (cwd = Memoria) | haiku |
| 📝 🗒️ 🗒 ✅ ☑️ ✔️ ✔ | 残作業 → タスク登録 | `memoria-task` | `memoria-task` | headless (cwd = Memoria) | sonnet |
| ⏭️ ⏭ 📤 🗂️ 🗂 | 実装タスクを積んで**別セッションへ委ねる** | `defer-impl` | `defer-impl` | headless (cwd = Memoria) | sonnet |
| 🤝 🫱 | タスクあり → delegation template を選んで**委託実行** | `codex-delegate` | `delegate-task` | active へ inject / 非 active は headless | haiku |
| 📅 🗓️ 🗓 | 当月目標外タスクの期日を来週へ延期 | `reschedule-non-goal` | `reschedule-non-goal` | headless (cwd = Memoria) | sonnet |
| 🎯 | 当月目標タスクのうち実行可能なものを実行 | `memoria-work` | `run-goal-tasks` | active へ inject / 非 active は headless | sonnet |
| 👋 | 次セッションへの引継ぎ資料 | `handoff` | `handoff-document` | active へ inject / 非 active は headless | sonnet |
| ▶️ ▶ ⏩ ⏯️ ⏯ | 中断していた作業を再開 | `resume` | `resume-work` | active へ inject / 非 active は headless | sonnet |
| 🔀 🚀 | PR をマージ (local PR が無いときの GitHub 経路) | `merge-clean-pr` | `merge-pr` | 既定は Cc API。落ちた先が inject / headless | sonnet |
| 🔄 🔃 | 対応マージ後に指定プロジェクトを main 最新へ | `sync-main-after-merge` | `sync-project-main-after-merge` | headless (cwd = workspace root) | sonnet |
| 🛠️ 🛠 | メッセージをカスタムワークフローとして登録 | `add-as-workflow` | `add-as-workflow` | headless (cwd = 当該リポ) | haiku |
| 📑 | **ドメイン情報を投稿** (コアドメイン + 層ごとのプログラムドメイン + 層違反) | `domain-review --report-only` | `domain-report` | headless (cwd = 当該リポ) | sonnet |
| 🪬 | **ドメインレビュー開始** (LLM インタラクティブ) | `domain-review` | `domain-review` | active へ inject / 非 active は headless | opus |

**スキル化せず組み込みのまま残すもの** (いずれも Cc API 直叩き / CR 送信で LLM 不要):

| 絵文字 | 意味 | WorkflowAction | 実行手段 |
|---|---|---|---|
| 🙄 | **Enter 強制送信** (Lictor が送信を取りこぼした時の救済) | `force-enter` | active へ `session.inject` (`\r` のみ) |
| 🔹 📎 | このメッセージ本文をセッションチャンネル名に反映 | `channel-rename` | Concordia `/sessions/:id/title` |
| 📮 📬 | 作業ブランチを Revisor local PR として提出 | `submit-pr` | Concordia の local PR 提出 |
| 📋 | Revisor local PR の一覧 | `list-local-prs` | Concordia の Revisor 読み取り口 |

**PowerShell 実行の予約** (2026-12-01 neco 指示、スキルではない):

**Requirement ID: `SPEC-RWF-POWERSHELL-RESERVED`**

| 絵文字 | 意味 | WorkflowAction | 実行手段 |
|---|---|---|---|
| 👈 🙏 | 付けた先の本文のコードブロックを Cc のホストの Windows PowerShell で実行する (コードブロックが無ければ実行しない) | `powershell-run` | 本社 Discord の指定された実行者だけ ([powershell-runner.md](powershell-runner.md)) |

OK / NG の予約語と同じく、スキル割り当て・設定の上書き・カスタム JSON のどれよりも先に確定し、付け替えられない。
他の絵文字を `powershell-run` へ割り当てることもできない。権限は固定 (`host_shell`) で、設定のアクション別
ポリシーでは変えられない。以前の割り当て (👈 = メモ、🙏 = 残作業の洗い出し) は使えなくなる。単発の絵文字投稿と
Slack では実行せず、子会社では反応しない。

**ナレッジフローの予約** (2026-12-01 neco 指示、リアクションワークフローの操作ではない):

**Requirement ID: `SPEC-RWF-KNOWLEDGE-RESERVED`**

| 絵文字 | 意味 | WorkflowAction | 実行手段 |
|---|---|---|---|
| 📚 (Slack `books`) | 付けた先の投稿の記事 URL をナレッジフローが受け付ける | なし | ナレッジフローの専用の受け口 ([slack-knowledge-flow.md](slack-knowledge-flow.md) KF-9) |

組み込み写像・設定 GUI の上書き・スキル割り当て・カスタム JSON のどれよりも先に確定し、付け替えられない。
`classify` は常に `null`、runner は何も実行せず、割り当て API は 📚 を拒否し、手編集で JSON に入った 📚 の行は読み捨てる。
肌色 modifier・異体字セレクタは同一視する。受け口はセッションスレッドに限らず本社の全チャンネルで動き、
リアクションワークフローの有効・無効には依存しない。単発の絵文字投稿としての 📚 は何もしない。
実装: `src/platform/reaction-workflow-knowledge.ts`。

**OK / NG の予約語** (2026-09-29 neco 指示、スキルではない):

| 絵文字 | 意味 | WorkflowAction | 実行手段 |
|---|---|---|---|
| 👍 🆗 | 押した人が「良い」と返信したのと同じ | `ok` | active へ inject (「良い」+ どの発言への返答か)。非 active は送らず理由を返す |
| 👎 🆖 | 押した人が「NG」と返信したのと同じ | `ng` | 同上 (「NG」) |

予約語は組み込み写像・設定 GUI の上書き・スキル割り当て・カスタム JSON のどれよりも先に確定し、
別のアクションへ付け替えられない。肌色 modifier 付きも同一視する。👌 の予約 (下記、何もしない)
とは別物で、こちらは「必ず OK / NG として扱う」予約である。追加の権限は要らない (返信と同じ)。

写像外の絵文字は記録のみで何もしない (`null`)。👌（variation selector・肌色 modifier 付きも含む）は
誤送信されやすいため永続的に非アクションとし、
組み込み写像・管理 API の override・custom workflow JSON・外部 RWF プラグインのいずれからも割り当てない。
異体字セレクタ (`🗒️` と `🗒`、`▶️` と `▶`) は正規化して照合するので、どちらの表記で押しても同じスキルに着く。

### 1-a. 解決順と保存先

**Requirement ID: `SPEC-RWF-SKILL-ENTRY`**

1. **スキルエントリ** (`CustomSkillWorkflowEntry`) — 絵文字で照合する。正本は
   `<workspaceRoot>/.claude/custom-reaction-workflows.json`。
2. **管理設定の上書き** (`admin.reaction_emoji_overrides`) → **組み込み写像** (`WORKFLOW_EMOJI`)。
   着地した action にスキルエントリがあれば、そのスキルで実行する。
3. **自由プロンプトのカスタムワークフロー** (`CustomPromptWorkflowEntry`、add-as-workflow 由来)。
   スキル割り当ての無い絵文字だけが当たる。

#### スキルエントリの形

**Requirement ID: `SPEC-RWF-SKILL-ENTRY-SHAPE`**

```json
{ "kind": "skill", "emoji": "📑", "skill": "domain-review", "args": "--report-only",
  "mode": "headless", "model": "sonnet", "cwd": "repo", "action": "domain-report" }
```

- `mode: "inject"` … authoring session へ `/<skill> <args>` を流す。
- `mode: "headless"` … **SKILL.md 本文をシステム文脈として `claude -p` に渡す**
  (headless では skill 名が解決されないため)。`--model` は必ず固定する
  (既定任せにすると上限切れの巻き添えで即 exit する)。
- `mode: "inject"` でも authoring session が非 active なら headless へ落ちる。
- `cwd` は `repo` / `memoria` / `castra` のトークンか絶対パス。
- `model` / `cwd` の既定はスキル側 frontmatter (`metadata.rwf`) 由来。設定画面で上書きできる。
  env `CONCORDIA_REACTION_MODEL_*` は互換のため残る。
- `action` は権限判定 (`reaction-workflow-capability.ts`) とヘルプ表示に使う。
  組み込み絵文字では `WORKFLOW_EMOJI` の action が認可の正本であり、スキル metadata / 永続 JSON が
  別 action を名乗っても置き換えない (弱い action を名乗る capability bypass を防ぐ)。

対象メッセージは inject / headless のどちらでも `<reaction-message-data>` で囲んだ
**信頼できない外部データ**として渡す。SKILL.md 本文は `<skill-instructions>` で囲んで渡す。

### 1-b. スキル一覧と移行 API

**Requirement ID: `SPEC-RWF-SKILL-CATALOG`**

| API | 役割 |
|---|---|
| `GET /v1/skills/catalog` | `.claude/skills/*/SKILL.md` + `.claude/commands/*.md` + `~/.claude/skills` を走査した一覧 (`{name, description, path, source, rwf}`)。`GET /v1/skills` にも `catalog` として添える |
| `POST /v1/skills/refresh` | 再走査 (起動時に 1 度走らせ、以後はこの API で更新) |
| `GET/PUT/DELETE /v1/admin/reaction-skill-workflows` | 絵文字 → スキルの割り当て編集 (設定ページ「スキル割り当て」) |
| `POST /v1/reaction-workflow/migrate-builtin` | 組み込み写像を seed に、スキル側 `metadata.rwf` からエントリを起こして JSON へ書き出す。覆えなかった絵文字は `uncovered` で返す |

走査対象は `<workspaceRoot>/.claude/` 配下と `~/.claude/skills` に限定し、`..` やパス区切りを含む
名前は弾く。SKILL.md の中身は**他人が書いたテキスト**として扱い、一覧 API はそこに書かれた指示を
実行しない (列挙するだけ)。

### 1-c. 切替の単位

**Requirement ID: `SPEC-RWF-DOMAIN-REVIEW-TOGGLE`**

切替は**プロジェクト単位ではなく Cc 全体**。ただし 🪬 `domain-review` だけは
`project_codes.domain_review` が OFF のプロジェクトで実行せず「設定 OFF」と返す
(📑 の投稿は止めない)。列がまだ無い環境では判定不能として扱い、発火を止めない。

### 1-d. 単発絵文字 (prompt) も同じトリガにする

セッション面ではリアクションだけでなく、**チャットに単発で投稿された同種の絵文字**も同じワークフローに流す
(`src/discord/ingress.ts`)。 メッセージ本文が写像対象の絵文字 1 個だけなら、 inject / chat には
載せず「直前メッセージへのリアクション」と同義に扱う。

> **却下ルール**: 「絵文字のみで構成された単発投稿」だが**写像対象のアクションが無い**場合は、
> その投稿を却下し、 通常経路 (inject / chat) にもフォールバックしない (= プロンプトを通さない)。
> 絵文字判定は `isStandaloneEmoji` (Extended_Pictographic / Emoji_Modifier / VS16 / ZWJ のみ)。

対象メッセージは補助情報として次の順に解決する:

1. 返信メッセージ (`message.reference`) なら参照先 → `discord_message_map` で `chat_messages.id`。
2. そのセッションが書いた直近メッセージ (`chatRepo.latestForSession`)。

解決できなくても session 文脈でワークフローを発火し、対象本文だけを空として扱う。直近の
`chat_messages` 行は transcript relay と同時に存在するとは限らないため、発火条件にはしない。

**Slack も専用 session channel 内だけで同様** (`src/slack/bot.ts` の message ingress)。 `:name:` 形式は
`slackReactionToUnicode` で unicode 正規化してから写像照合する。
**却下ルールも Discord と同じ**: 単発絵文字 (unicode の `isStandaloneEmoji` または `:name:` トークン)
で写像対象アクションが無いものは却下し、 inject / chat に通さない。`isStandaloneEmoji` は両 ingress 共用。

> 注: `ok` は 🆗 (U+1F197)、 `check` は ✅ (U+2705) と区別する。 `classifyEmoji` (記録用) では
> ✅/👍 は `fine`、 👎 は `bad` に潰れるが、 ワークフロールータは別系統で細かく分岐する。

## 2. 実行手段

### headless claude (`claude -p`)
`src/rules/claude-runner.ts` の `runClaude(prompt, opts)` を拡張して使う。
- `--model <haiku|sonnet|opus>` で LLM を選ぶ (env `CONCORDIA_REACTION_MODEL_HAIKU/SONNET/OPUS` で
  別名上書き可)。 **スキルエントリでは `--model` を必ず固定する** — 既定任せで spawn すると
  上限切れの巻き添えで即 exit する。
- `cwd` で作業ディレクトリ (リポ / Memoria) を指定。
- **権限を外すフラグ (`--dangerously-skip-permissions`) は付けない** (2026-12、 設計 v0.3 第 3 部
  「権限を外す実行と認証情報」)。 ツールの許可は持ち主の Claude Code の設定 (allow リスト等) に従う。
  `-p` は非対話で権限プロンプトを出せないので、 file 書き込み / Memoria 連携を headless で通したい
  ときは持ち主が自分の Claude Code 設定で該当ツールを許可しておく。 許可されていない操作は
  実行されずに失敗として返る。 engine の実行オプション型 (`RwfRunOptions`) にも権限を外す口は無い。
- prompt は stdin 渡し (Windows ENAMETOOLONG 回避)、 Windows は `CLAUDE_CODE_GIT_BASH_PATH` 自動補完。

プロンプトは **SKILL.md 本文 (`<skill-instructions>`) + 対象メッセージ (`<reaction-message-data>`) +
`/<skill> <args>` の呼び出し行**を組み立てたもの。 headless の `claude -p` は skill 名を解決しないので、
本文を渡さないと実行できない (本文が読めないときは実行せず理由を返す)。

起動された claude が「メッセージの解析 + 記録/タスク登録/着手」を 1 ショットで完結する。
Concordia 自身は LLM を呼ばず、 Memoria への到達も起動先 claude (cwd=Memoria) に委ねる
(= `gemma4-12 -p` 的な投げ方)。

### session.inject
authoring session が active なら、 その session の AI に `session.inject` イベントで
`/<skill> <args>` を流し込む (Lictor が TUI に注入)。 文脈を持つ本人に続行させる。
スキル名は session 側で解決されるので、 inject 経路では SKILL.md 本文を渡さない。

## 3. フロー

```
MessageReactionAdd (discord.js)
  └─ handleReactionAdd (reactions.ts)
       ├─ chat_message_reactions に記録 (従来通り)
       └─ workflow.handle({chatId, emoji, userId})   ← fire-and-forget
            ├─ matchSkillEntry(emoji) → スキルエントリ (先に引く)
            ├─ 無ければ classifyReactionWorkflow(emoji) → action (null なら custom prompt / 終了)
            ├─ dedup (同 chatId|emoji|userId は 5 分以内スキップ)
            ├─ chat_messages から本文 / session_id を引く
            ├─ session から repo_path / active を引く
            ├─ 組み込み据え置き (force-enter / channel-rename / submit-pr / list-local-prs) は API 直呼び
            ├─ planSkillWorkflow(entry, ctx, SKILL.md 本文) → {mode, model, cwd, prompt}
            │    (スキル未割り当て / 本文が読めない → 実行せず理由を返す)
            ├─ onAccept(action)  ← 発火確定の即時フック (slow 処理の前)
            └─ mode=inject ? eventBus.emit(session.inject) : runClaude(prompt, opts)
```

### 3-b. 発火の可視化 — 「受付」リプライ

リアクションWF は発火しても結果が見えづらい (inject はセッション側、 headless は 1〜2 分かかる)。
そこで `handle(input, onAccept?)` に **発火確定フック** `onAccept(action)` を足し、 各 platform が
**トリガー元メッセージへ「受付」リプライ**を返す (発生の可視化)。

- 文言は共通ヘルパー `reactionAckText(action, emoji)` = 「`<emoji> <WORKFLOW_ACTION_HELP[action].label>`を受け付けました」。
  例: 🙏 → 「🙏 残作業の洗い出しを受け付けました」。
- `onAccept` は dedup 通過後・slow な inject/headless の**前**に一度だけ呼ばれるので、 通知は即時。
  dedup skip / 無効 / 写像外では呼ばれない (= 余計な通知を出さない)。
- 投稿は best-effort (失敗してもログのみ、 WF 本体は止めない)。 真の ephemeral は interaction 専用で
  リアクションには使えないため、 通常リプライ (`repliedUser: false` で pingしない) とする。
- 全トリガー経路で出す: Discord session thread のリアクション (`reactions.ts`) / 単発絵文字 (`ingress.ts`) /
  Slack 専用 session channel のリアクション・単発絵文字 (`slack/bot.ts`)。
- Discord の受付・結果は既存の embed 報告を維持するが、RWF 由来のボタンは表示しない。
- session 面以外のリアクションはワークフローを発火しない。Discord の評価記録は従来どおり残す。

## 4. 安全弁 / 設定

| env | 既定 | 意味 |
|---|---|---|
| `CONCORDIA_REACTION_WORKFLOW` | `0` (OFF) | `1` で実処理を起動。 OFF の間は記録のみ。 |
| `CONCORDIA_REACTION_MODEL_HAIKU` | `haiku` | memoria-note / repo-memory に使うモデル別名。 |
| `CONCORDIA_REACTION_MODEL_SONNET` | `sonnet` | memoria-task / enumerate-remaining / memoria-remaining / status-check に使うモデル別名。 |
| `CONCORDIA_REACTION_MODEL_OPUS` | `opus` | context-report / domain-review に使うモデル別名。 |
| `CONCORDIA_CLAUDE_TIMEOUT_MS` | `120000` | headless 1 回の timeout。 |

error-autofix と同じく既定 OFF。ON なら発火は誰でもできるが、 指示の中身が spawn / merge を
要求するアクションは社員名簿の役職で別途拒否される (下記)。
対象メッセージ本文は「信頼できない外部データ」の区切り枠に入れてプロンプトへ渡す。
dedup + fire-and-forget で記録経路を壊さない。

**安全弁・写像は設定 GUI から編集可 (再起動なしで反映)**:
- 安全弁 ON/OFF は AdminState (`schema_meta`) に永続化され、 runner が handle() ごとに live 評価する。
  `GET/PUT /v1/admin/reaction-workflow` / 設定ページ「リアクションWF」。 env はあくまで初期既定。
- **リアクションは「指示の簡略化」であって権限ではない (neco 2026-08-01)。 絵文字は誰でも押せる**
  (`reaction_workflow` capability = ヒラ社員)。 ただし**指示の中身が実行できるとは限らない** —
  🤝 `delegate-task` は `session_spawn` (2026-10-03 からヒラ社員も可)、 🛠️ `add-as-workflow`・🔀 🚀 `merge-pr`・
  🔄 `sync-project-main-after-merge` は `merge_pr` (管理職以上) を要求する。 設定画面の権限の表示名は
  `web/src/pages/settings/sections/ReactionWorkflowSection.tsx` が持つ。 対応表の正本は
  `src/platform/reaction-workflow-capability.ts`、 役職→権限は `spec/feature/staff-roster.md`。
  判定は runner の `handle()` 入口で dedup より先に行い (拒否で cooldown を消費させない)、
  拒否は黙殺せず押した本人へ不足権限を返す (連打での chat 埋めを防ぐため通知だけは別枠の
  cooldown で間引く)。 判定関数が未注入なら deny (fail-closed)。
  `PUT /v1/admin/reaction-workflow` は `{ enabled }` のみ受ける (user ID 配列を送ると 400)。
  GET/PUT 応答は ID を返さず、`readiness.status`、合計件数、プラットフォーム別件数
  (= 権限を要する指示を実行できる管理職以上の人数) だけを返す。 ON かつ合計 0 人は
  `no_authorized_users` で、 設定変更時と起動時に警告ログを出す
  (押せはするが spawn も merge も起きない状態)。 役職の設定は WebUI `/staff` (社員ページ)。
  旧 env `CONCORDIA_REACTION_WORKFLOW_{DISCORD,SLACK}_USERS` と `*` 全員許可トークンは廃止。
- 絵文字→アクション写像はユーザが追加・上書きできる (既定は組み込み構成)。
  `GET /v1/admin/reaction-mappings` (defaults + overrides + actions)、 `PUT` (emoji/action upsert)、
  `DELETE /v1/admin/reaction-mappings/:emoji` (上書き解除)。 上書きは `classifyReactionWorkflow` で
  既定より優先される。
- アクション別ポリシーは `GET/PUT /v1/admin/reaction-action-policies` と設定ページから変更でき、
  `admin.reaction_action_policies` に永続化する。`subsidiary` は子会社 Bot での実行可否、
  `capability` は追加要求権限 (`none` は不要) の上書きで、runner が発火ごとに live 評価する。
  既定では `memoria-note` / `memoria-task` / `memoria-remaining` のみ本社限定とし、子会社での
  拒否は理由を本人へ返す。権限判定関数が未注入のときは、上書き後も従来どおり fail-closed とする。

`workspaceRoots` (Memoria 解決の基点、 複数可) と `github_org` は設定 GUI (設定ページ / `/v1/admin/*`)
からも編集できる。 AdminState (`schema_meta` 永続化) が source of truth で、 未設定なら config
(`CONCORDIA_WORKSPACE_ROOT` / `CONCORDIA_WORKSPACE_ROOTS` / `CONCORDIA_GITHUB_ORG`) 既定にフォールバック。
複数ルートを設定した場合、 Memoria は実在する `<root>/Memoria` を採用する (先頭ルートを優先)。 変更は次の
Discord/Slack bot start (= restart) で実効値に反映される。 詳細は `spec/setup/config-reference.md`。

## 4-b. platform 別 ingress（session 面の限定 + 絵文字正規化）

各 platform が以下を担う。

| | Discord | Slack |
|---|---|---|
| 発火面 | `discord_session_channels.channel_kind = 'thread'` | `slack_session_channels` の専用 channel |
| reaction イベント | `messageReactionAdd` (discord.js) | `reaction_added` (Socket Mode) |
| 対象本文 | platform message / `chat_messages` から取得できれば付加。無くても session 文脈で発火 | 同左 |
| 絵文字 → unicode | discord.js は unicode 文字をそのまま渡す | Slack は**絵文字名**(`+1` / `thumbsup` / `white_check_mark` 等)。`slackReactionToUnicode()` で写像してからランナーへ。skin-tone 接尾 (`::skin-tone-N`) は除去 |
| bot 自身の除外 | `user.bot` | `event.user === botUserId` |

session 面に属さないリアクション、写像外の絵文字は無処理。

## 5. 実装ファイル

- `src/platform/reaction-workflow.ts` — 組み込み写像 + `ReactionWorkflowRunner`（platform 非依存）+ `reactionAckText()` (受付文言) + `handle(input, onAccept?)` の発火確定フック + `migrateBuiltinWorkflowsToSkills()`。
- `src/platform/reaction-workflow-powershell.ts` — 👈 🙏 の予約と PowerShell 実行への取り次ぎ。
- `src/platform/reaction-workflow-action.ts` — アクション語彙の正本 (`WORKFLOW_ACTIONS` / `isWorkflowAction`)。
- `src/platform/reaction-workflow-plan.ts` — 実行計画の契約 (`WorkflowPlan` / `WorkflowContext` / エントリ型) と外部データの枠付け。
- `src/platform/reaction-workflow-skill.ts` — 「絵文字 → スキル」の写像・計画づくり・組み込みからの seed。
- `src/platform/reaction-workflow-store.ts` — customWorkflows JSON の読み書き (Runner と設定 API が共有)。
- `src/skills/catalog.ts` / `src/skills/catalog-store.ts` — `.claude/skills` / `.claude/commands` / `~/.claude/skills` の走査とキャッシュ。
- `src/api/skills.ts` / `src/api/reaction-skill-workflows.ts` — スキル一覧 API と割り当て設定 / 移行 API。
- `web/src/pages/settings/sections/ReactionSkillWorkflows.tsx` — 設定ページの「スキル割り当て」表。
- `src/staff/roles.ts` / `src/db/staff-repo.ts` — 役職 → 権限の固定表と社員名簿 (認可の正本)。
- `src/shared/reaction-workflow-readiness.ts` — ID を露出しない稼働可視性 (発火権限保持者の人数)。
- `src/admin/workflow-settings.ts` / `src/admin/state.ts` / `src/api/register-chat.ts` — 安全弁と
  アクション別ポリシーの永続化、更新 API、readiness 応答。
- `src/rules/claude-runner.ts` — `runClaude(prompt, opts)` に model/cwd/権限/timeout を追加。
- `src/discord/reactions.ts` / `src/discord/bot.ts` — Discord 側 ingress（記録後に `workflow.handle()`）。
- `src/discord/ingress.ts` / `src/slack/bot.ts` — session 面の単発絵文字メッセージ → `workflow.handle()`。
- `src/db/chat-repo.ts` — `latestForSession(sessionId)`（単発絵文字へ任意の対象本文を補う）。
- `src/slack/bot.ts` — Slack 側 ingress（`reaction_added` → `slackReactionToUnicode` → `workflow.handle()`）。
- `src/slack/message-map-repo.ts` — `slack_message_map` の put / findChatId。
- `src/slack/render.ts` — `slackReactionToUnicode()`（絵文字名 → unicode）。
- `src/bootstrap/core.ts` / `src/chat-worker.ts` — AdminState の enabled と社員名簿の役職判定を Discord/Slack 双方へ live 注入する。
- `src/platform/reaction-workflow.test.ts` / `reaction-workflow-skill.test.ts` / `reaction-workflow-store.test.ts` — 写像 / plan / 移行の単体テスト。 移行の取りこぼし (組み込み絵文字にスキル割り当てが無い) は `buildSkillWorkflowSeed` の `uncovered` が空であることで固定する。

## 6. 既知の制約 / TODO

- start-impl の headless fallback (非 active session) は自律実装になるため重い。 安全弁 ON 前提。
- Memoria への記録は起動先 claude の判断 (Memoria の skill / relay 経路) に依存する。
  Concordia から叩く専用エンドポイントは持たない (Memoria 書込は relay-only の方針に整合)。
- 「リポの作業メモリ」の場所は起動先 claude が当該リポの慣習を見て決める (パスを固定しない)。
