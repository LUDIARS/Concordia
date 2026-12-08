---
title: Cc 経由の相談を API で直接動かす
id: SPEC-CC-SEPARATE-ACCOUNT-SESSION
status: draft
domain: consultation
---

# Cc 経由の相談を API で直接動かす

> 所属ドメイン: consultation (実装は `src/consultation/api/`、配線は `src/api/register-core.ts`)
> 関連: [ワンショットの別アカウント固定](separate-account-one-shot.md) · [技術相談](tech-consultation.md) §6 ·
> [ログの保存期間](../data/log-retention.md) · [設定リファレンス](../setup/config-reference.md)
> 決定の出所: 分散実行の設計 v0.4 §2 の例外表、2026-12-06 持ち主の判断
> 「Cc 経由の相談（consult）は、CLI（Claude Code・Codex のバイナリ）を使わず、API を直接呼んで動かします。」
> 2026-12-06 持ち主の判断 (2): 子会社の相談課など組織外の依頼者も、自社サービスの利用者として組織のキーで相談を受ける。

## 1. 目的

プロジェクトを持たない相談部署の相談 (tech-consultation.md §6) を、Claude Code・Codex の CLI と Lictor を使わず、
Cc が組織名義の API キーで API を直接呼んで動かす。CLI の対話セッションは、その PC の個人ログインへ落ちる経路を
断ち切れない (相談専用の設定フォルダに個人のログインが置かれていた可能性が高い)。この経路を消す。

**例外表の記載 (2026-12-06 持ち主の判断)**: Cc 経由の相談は API を直接呼んで動かす。設計書
(`spec/plan/2026-12-05-distributed-execution-design.md` §2 の例外表) にも同じ行を置く。

**組織外の依頼者 (2026-12-06 持ち主の判断)**: 子会社の相談課など組織外の依頼者も、自社サービスの利用者として、組織のキーで
相談を受ける。API を直接呼ぶ形 (Anthropic Commercial Terms A.1 が認める、自社の利用者に向けたサービスへの組み込み) で、
CLI・個人の契約は使わない。依頼者の範囲と止め方・上限は §4・§8 で決める。

**Usage Policy の責任**: 組織のキーで受けた相談は、依頼者が組織外でも、Anthropic・OpenAI の利用規約と Usage Policy の上では
組織 (キーの持ち主) の利用として扱われる。依頼者の違反は組織の違反になる。このため、相談の情報保護の判定 (§2 の
CC-CONSULT-API-07)・組織キー予算 (§8)・止める仕組み (§4.3) を外さない。違反の疑いがあれば、まず依頼者を止める。

## 2. 不変条件

- **CC-CONSULT-API-01** 相談は CLI・Lictor・PTY・相談専用の設定フォルダ (`.claude-config` / `.codex-home`) を使わない。
  admin spawn は相談部署の起動で `sessionSpawn` を呼ばない。
- **CC-CONSULT-API-02** キーは `CONCORDIA_ANTHROPIC_API_KEY` (Anthropic) / `CONCORDIA_OPENAI_API_KEY` (OpenAI) だけ。
  無ければ起動しない (503 `separate_account_unconfigured`)。起動後にキーが無くなっていれば API を呼ばず、未設定の知らせを返す。
  個人のログインへは落とさない。キーの値はログ・応答・spec・テストに書かない (テストは仮の値)。
- **CC-CONSULT-API-03** 依頼者は Discord / Slack の受付が確かめて Cc の受付の控えに残した ID だけを使い、受ける範囲 (§4) の
  依頼者だけを起動する。HTTP の起動要求に書かれた依頼者 ID は認可に使わない。控えが無い・使えない・食い違うなら 403
  `consult_intake_unverified`、範囲の外なら 403 `consult_requester_unverified`、止めた依頼者なら 403 `consult_requester_blocked`。
- **CC-CONSULT-API-08** 相談の情報保護の判定 (`consultationSafety`) が無ければ、相談 API は起動しない (503 `consult_safety_unavailable`)。
- **CC-CONSULT-API-09** API を呼ぶたびに、[組織キー予算](org-key-budget.md) で最大の費用を予約し、応答のあとで精算する (§8)。
  予約が通らなければ API を呼ばない。費用を確かめられない呼び出し (単価の無いモデル・回数に上限の無い道具) は予約が通らない。
  予算の口が無ければ相談 API は起動しない (503 `org_budget_unavailable`)。
- **CC-CONSULT-API-10** 相談者には定型文だけを見せる。env の名前・エラーの詳細・応答の本文の断片はログにだけ出す。
- **CC-CONSULT-API-04** 相談に渡す道具はサーバー側の Web 検索・Web 取得と、Cc 側の公開リンク取得 (`fetch_link`) だけ。
  ローカルのファイル・シェルには触れさせない。サーバー側の道具は `allowed_callers: ["direct"]`、Web 取得は
  `url_sources.client_tool_results: none` で、子会社・組織外の相談には Web 取得を渡さない (§7)。
- **CC-CONSULT-API-05** 回答はキーの伏せ字 (`redactSecrets`) を通し、transcript-frame の受け口 (相談の情報保護の判定・保存・中継) を通して返す。
  費用は組織キー予算の台帳 (`org_budget_ledger`) に呼び出しごとに残す (`cost_one_shot_calls` には書かない)。
- **CC-CONSULT-API-11** 最初の回答より前に、相談の始めの通知 (AI が作ること・自分で確かめること・AI 事業者へ送ること・
  技術相談に限ること・18 歳未満は受けないこと) を 1 度だけ出す ([組織キー予算](org-key-budget.md) §8.2)。出せなければ答えない。
- **CC-CONSULT-API-07** 相談者の発言は API へ渡す前に相談の情報保護の判定 (phase `prompt`) を通す (起動時の依頼本文は admin spawn の判定、
  続きの発言は進行役の判定。CLI の相談ではフック `tools/consultation-harness.mjs` が担っていた)。止めた発言は API に渡さず、
  transcript にも本文を残さない (代わりの印だけを残し、相談者には決まった文面で知らせる)。
- **CC-CONSULT-API-06** 相談部署のセッションは CLI の `--resume` で再開しない (`consult_resume_not_supported`)。

## 3. 部品と状態の持ち主

| 部品 | 場所 | 種類 |
|---|---|---|
| 受ける範囲・止めた依頼者の判定 | `src/consultation/api/consult-api-requester.ts` | 純関数 |
| 受付の控え・止めた依頼者の表 | `src/db/consult-intake-repo.ts` (migration 174 `consult-intake-migration.ts`) | adapter |
| 受付の控えを作る (Discord) | `src/discord/consult-intake-voucher.ts` | adapter |
| 止めた依頼者の管理 API | `src/api/consult-blocks.ts` (`/v1/admin/consult-blocks`) | adapter |
| 設定 (履歴の長さ・Web 取得のドメイン・OpenAI の開閉、読むのをやめた env) | `src/consultation/api/consult-api-config.ts` | adapter (env) |
| 履歴の切り詰め | `src/consultation/api/consult-api-limits.ts` | 純関数 |
| 見積もりの部品 (要求本文から文・画像・PDF のページ数) | `src/consultation/api/consult-api-estimate.ts` | 純関数 |
| 見積もりの単価・道具の回数の段 | `src/consultation/api/consult-api-call-estimate.ts` | 純関数 |
| 呼び出しごとの予約と精算 (meter) | `src/consultation/api/consult-api-meter.ts` | application |
| 起動前の判定・ターンの予算の口・仮名の ID | `src/consultation/api/consult-api-budget.ts` | application |
| 始めの通知 | `src/consultation/api/consult-api-notice.ts` | 純関数 |
| 呼び出し先 (API・モデル・effort) | `src/consultation/api/consult-api-model.ts` | 純関数 |
| 履歴の組み立て | `src/consultation/api/consult-api-history.ts` | 純関数 |
| 添付の読み込み | `src/consultation/api/consult-api-attachments.ts` (+ `consult-api-attachment-text.ts`) | adapter |
| system prompt | `src/consultation/api/consult-api-prompt.ts` | 純関数 |
| HTTP (再試行・時間切れ) | `src/consultation/api/consult-api-http.ts` | adapter |
| Anthropic Messages API | `src/consultation/api/anthropic-consult-client.ts` | adapter |
| OpenAI Responses API | `src/consultation/api/openai-consult-client.ts` | adapter |
| 公開リンク取得の道具 | `src/consultation/api/consult-fetch-link-tool.ts` (中身は `tools/consult-fetch-bridge.mjs`) | adapter |
| セッションの登録 | `src/consultation/api/consult-api-session.ts` | application |
| ターンの進行 | `src/consultation/api/consult-api-runner.ts` | application |
| 部品の結線 | `src/consultation/api/consult-api-runtime.ts`、`src/api/register-core.ts`、`src/bootstrap/org-budget-runtime.ts` | composition |

キーは `src/rules/separate-account-key.ts` が Cc の起動時に env から外して持つ。読むのは `consult-api-runtime.ts` と、
起動の可否を見る `separateAccountKeyPresence()` だけ。

## 4. 依頼者を受ける範囲

ここで決めるのは「相談 API の依頼者を受ける範囲」だけ。名簿 (`staff_members`) と入力の権限は、この判定のためにだけ読み、
ほかの AI 実行 (作業セッション・委任・ワンショット) の認可には使わない。

### 4.1 依頼者の ID は受付の控えから取る

- Discord の受付 (フォーラムの投稿者・スラッシュコマンドの実行者・個別相談の依頼者) は Discord が確かめた ID を、
  Cc の DB の受付の控え (`consult_intake_vouchers`: 依頼者 ID・子会社 ID・guild・チャンネル・期限 10 分・使った時刻) に残し、
  起動要求 (`/v1/admin/spawn-session`) には控えの ID (`consult_intake_voucher`) だけを載せる。受付は Cc 本体とは別のプロセス
  (chat-worker) でも動くが、同じ DB を開く。
- Cc は控えを 1 回だけ使う。依頼者・子会社・相談部屋 (guild・チャンネル) は控えの値を使う。要求の `subsidiary_id` と控えの子会社、
  要求の `requester_discord_user_id` (前提データ・予算の判定に使う値) と控えの依頼者が食い違えば断る。
- HTTP の要求に書かれた依頼者 ID だけでは起動しない (WebUI・API・Slack からの起動は控えが無いので断る)。
- 控えは期限から 1 日で消す。本文は持たない。

### 4.2 受ける範囲

| 相談課 | 受ける依頼者 |
|---|---|
| 子会社の相談課 | その子会社の受付が確かめた依頼者なら誰でも (子会社の利用者・組織外の依頼者を含む)。範囲の印は `subsidiary` |
| 本社の相談課 | 入力の権限 (`inputAuthority`) が `owner` か `trusted`、またはスタッフ名簿に人が手を入れた行がある人 (役職が `staff` 以外・メモがある・`updated_at > first_seen_at`)。範囲の印は `head-office` |

発言しただけで自動に載った名簿の行 (役職 `staff`・メモ無し・未更新) は数えない (T8 の migration 173 で消した行と同じ形)。
範囲の印は `consult_api.scope` に入れ、子会社 (`subsidiary`) では Web 取得と社内資料の地図を渡さない。

### 4.3 止める

- 管理 API (`x-concordia-admin-token` が要る): `GET /v1/admin/consult-blocks`、`POST /v1/admin/consult-blocks`
  `{platform, requester_id, reason?}`、`DELETE /v1/admin/consult-blocks/:platform/:requester_id`。表は `consult_requester_blocks`。
- env `CONCORDIA_CONSULT_BLOCKED_REQUESTERS` は **廃止した** (F18 の B4、2026-12-09)。読まない。設定されていれば起動時に警告だけ出す。
  止める口は管理 API に一本化した。表を生の ID ではなく HMAC で持つ形は [組織キー予算](org-key-budget.md) §7.3 (F18 の B9)。
  止めた印は規約違反のものだけを期限付き (1 年) で残す (持ち主の判断 D12)。18 歳未満と分かった依頼者もここで止める (D13)。
- 止めた依頼者は、起動前の組織キー予算の判定 (停止スイッチの次) で 403 `consult_requester_blocked` (止めた記録を残す)。動いている相談でも次の発言から API を呼ばず、定型文
  「この相談はお受けできません。」だけを返す (発言の本文は残さない)。

## 5. API とモデル

| 役職 (tech-consultation.md §3.1) | API | モデル | 差し替え |
|---|---|---|---|
| エンジニア・企画・不明・未入力 | Anthropic Messages API | `claude-opus-5-5` (claude-api スキルで確認) | `CONCORDIA_CONSULT_ANTHROPIC_MODEL` |
| デザイナー・サウンド | OpenAI Responses API (開けたときだけ) | 役割表の codex `astra` | `CONCORDIA_CONSULT_OPENAI_MODEL` |

- **OpenAI の経路は既定で閉じる** (`CONCORDIA_CONSULT_OPENAI_ENABLED` が `1` / `true` のときだけ開く)。実キーでの確認が済むまで、
  デザイナー・サウンドの相談も Anthropic で動かし、起動要求が codex を明示したら 503 `consult_api_openai_disabled`。

- effort は medium。Anthropic は `thinking: {type: "adaptive"}`、`output_config: {effort: "medium"}`、最上位の `cache_control`、
  拒否に備えたサーバー側の切り替え (`fallbacks: "default"`、beta `server-side-fallback-2026-07-01`) を付ける。
- OpenAI は `store: false` (会話を OpenAI 側に残さない)、`reasoning.effort`、`include: ["reasoning.encrypted_content"]`。
- 起動要求がテンプレート・provider・モデルを明示したときはそれに従う (claude → Anthropic、codex → OpenAI)。それ以外の provider は
  400 `consult_api_provider_unsupported`。モデルが決まらなければ 503 `consult_api_model_unavailable`。
- SDK は共有の node_modules を変えないため使わず、fetch で呼ぶ。429・5xx は 2 回まで再試行 (retry-after を守り 30 秒まで)、
  1 回の呼び出しは 10 分で打ち切る。1 ターンの呼び出しは 8 回まで (pause_turn・道具の往復を含む)。
- 応答は stream しない。`max_tokens` は 16,000 (長さの上限で途切れたらその旨を添える)。stream にすると長い回答で 10 分の
  打ち切りに掛かりにくくなるが、Discord への中継は最終回答 1 回なので、今は入れていない (後続: §10 の L4)。
- 回答は最後の呼び出しの文だけを使う (道具を使う前の前置きは入れない)。
- サーバー側の切り替え (fallback) の後に応答を送り直すとき (pause_turn・Cc 側の道具の往復) は、公式の手順どおり、最後の
  `fallback` ブロックより前の `thinking` / `redacted_thinking` / `tool_use`、対になっていない `server_tool_use`、知らない種類を落とす。
  落とした `tool_use` は実行しない。

## 6. セッションと履歴

- 起動: admin spawn (`/v1/admin/spawn-session`) が相談部署と判定したら、情報保護の判定の有無・受付の控え・受ける範囲 (§4)・
  呼び出し先・キーの順に確かめ、`sessions` に `provider = "consult-api"` の行を作る (cwd = 役職フォルダ、metadata に
  `consult_api {vendor, model, effort, scope, requester}` と Discord の結び付け `discord_source_guild_id` / `discord_source_channel_id` /
  `discord_requester_user_id` / `discord_startup_task`)。`session.started` を出し、相談部屋への結び付けを待ってから (最大 30 秒)
  初回の指示で 1 ターン目を呼ぶ。応答は `{ok, session_id, pid: null, consult_api: {vendor, model}}`。
- `consult_api` の印は Cc 自身が登録するときだけ書く。`PATCH /v1/sessions/:id`・Lictor の登録の metadata では書けない
  (`src/api/sessions/shared.ts` の保護キー)。

### 6.1 2 通目以降 (依頼者の続きの発言)

- Discord の受け口 (`src/discord/ingress.ts`) は、相談 API のセッションでは `consult_api.requester` と同じ人の発言を、
  持ち主の採用を待たずに渡す (`isRegisteredConsultRequester`、`src/conversation-hold/hold-policy.ts`)。相談 API では依頼者の続きの
  発言が相談そのものなので、D8 (個人契約のセッションでは他人の発言を保留する) の保留の対象にしない。組織のキーの経路で、
  持ち主の個人契約には触れない。
- ほかの人の発言は従来どおり (持ち主は渡す、それ以外は保留)。ただし進行役 (`consult-api-runner.ts`) が API に渡すのは依頼者本人の
  発言だけで、持ち主・採用された他人の発言・Cc の自動の注入 (作業ポリシー・終了の指示・催促など) は渡さない。
- Slack の受け口は相談 API の起動を持たないので、Slack では続きの発言の例外を設けない。
- 同じセッションの発言は順に処理する。続きの発言は API へ渡す前に情報保護の判定 (phase `prompt`) を通す。

### 6.2 履歴

- 履歴は Cc が持つ。置き場所は他のセッションと同じ `transcript_logs` で、毎ターン transcript から組み立てる
  (相談者の発言 role=user と、最終回答 role=assistant・phase=final_answer だけ。考える過程・道具の呼び出しは持ち越さない)。
- 推定トークン数 (ASCII 4 文字で 1、それ以外は 1 文字で 1) の上限 (`CONCORDIA_CONSULT_HISTORY_MAX_TOKENS`、既定 60,000) を超えたら
  古い発言から落とす。最新の相談者の発言は必ず残す。
- 添付は、その添付を書いた発言のターン (最新の相談者の発言) でだけ送る。後のターンの履歴には添えない。

### 6.3 保存の実態

| 置き場所 | 中身 | 期間 |
|---|---|---|
| `transcript_logs` (Cc) | 相談者の発言・最終回答 (情報保護の判定で止めた発言は本文を残さない) | 7 日で zip へ退避し、zip は 23 日で消す ([log-retention.md](../data/log-retention.md)、T8) |
| `sessions.metadata.discord_startup_task` (Cc) | 初回指示の全文 (相談部屋へ依頼として写す) | transcript と同じ 7 日で消す (sweeper が `json_remove`) |
| `org_budget_ledger` ほか組織キー予算の表 (Cc) | 呼び出しごとのトークン数・費用・依頼者の HMAC。本文は持たない | [組織キー予算](org-key-budget.md) §10.3 |
| `sessions.metadata` の依頼者の ID (`discord_requester_user_id`・`consult_api.requester`) | 受付が確かめた生の ID (続きの発言の判定に使う) | 終わったセッションから 180 日で落とす (`CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS`、保存期間の掃除の `consult-api-requester-ids`) |
| `sessions.metadata.consult_api.org_budget` | 予算の人と会社の行の ID (生の ID ではない。同時セッション数を数える) | セッションと同じ |
| `consult_intake_vouchers` (Cc) | 依頼者 ID・子会社・相談部屋。本文は持たない | 期限 (10 分) から 1 日 |
| Anthropic | 要求・応答 | 契約で決まる (DPA・ZDR の有無)。`allowed_callers: ["direct"]` にしてあり、Web 検索・取得は ZDR の対象になれる形 |
| OpenAI | 要求・応答 | `store: false` でも悪用監視のログが最大 30 日残る。残さないには ZDR の契約が要る。Web 検索の検索語にはモデルが相談の内容から作った語が出る |

- 履歴が保存期間を過ぎて欠けたセッション (始まりが 7 日より前) では、次の回答の先頭に一度だけ「古いやりとりは保存期間を過ぎて
  消えた」旨を添える (知らせた文が transcript に残っている間は繰り返さない)。

### 6.4 終了・見回り・再起動

- 終了: `/end-session` と管理の停止 (`/v1/admin/stop-session/:id`) は、止めるプロセスが無いので ended にして session-end フローだけ行う。
  終了の指示の注入と `session_end_pending_at` の印は付けない (完了通知が来ないので lost に移されるため)。
  `session.ended` / `session.lost` で進行中の呼び出しを止める (Cc 側の道具の子プロセスも止める)。
- 見回り: 接続も heartbeat も無いので、通常の lost の判定から外し、静止が 1 日 (`CONSULT_API_IDLE_LOST_SEC`) 続いたら lost にする。
- 再起動: Cc を再起動しても履歴は transcript にあるので、次の発言から同じ履歴で続く。再起動の間に届いた発言は扱わない。

## 7. 道具と添付

- Anthropic: サーバー側の `web_search_20260318` と `web_fetch_20260318` (各 5 回まで)。`pause_turn` は応答をそのまま足して送り直す。
  - どちらも `allowed_callers: ["direct"]` (モデルが直接呼ぶだけ。code execution 経由の動的フィルタを使わない。ZDR の対象にするため)。
  - Web 取得は `url_sources: {client_tool_results: {type: "none"}}` (Cc 側の道具 `fetch_link` の結果に出た URL は取得させない。
    相談者の発言と検索結果の URL だけ)。
  - Web 取得は本社の相談 (`scope = head-office`) だけに渡す。子会社・組織外の相談には渡さない (Web 検索と `fetch_link` は渡す)。
  - Web 取得を許すドメインは `CONCORDIA_CONSULT_WEB_FETCH_ALLOWED_DOMAINS` (カンマ・空白区切り) で `allowed_domains` に渡せる。
    組織全体では、Console の **Settings → Capabilities** (https://platform.claude.com/settings/capabilities、組織の管理者だけ) で
    Web 取得・Web 検索を止めたり、許すドメイン・止めるドメインを決めたりできる。Console の設定が API の要求より優先される。
- OpenAI: サーバー側の `web_search`。Web 取得のサーバー道具は使わない。検索語はモデルが相談の内容から作るので、相談の内容が
  OpenAI の検索に渡る (§6.3)。
- Cc 側の `fetch_link`: 相談者が送った公開の Notion / Google Drive・登録サイトのリンクを読む。中身は従来の取得器
  (`tools/consult-fetch-bridge.mjs`、取得先の許可リストは `<置き場所>/_source/tools/fetch-link/`) をそのまま使い、
  呼ぶたびにセッションが active か・相談の情報保護の判定 (phase `tool`) を通るかを確かめる。中断の合図は取得の子プロセスだけを止める
  (Cc のプロセスの合図には触れない)。
- 役職フォルダの指示 (`AGENTS.md`) とスキル (`.agents/skills`) は Cc が読んで system prompt に載せる。本社の相談だけ社内資料の地図を添える。
- 添付: Discord の受け口が発言の本文に書いた添付の保存先のうち、相談者の添付の置き場所の中のものだけを Cc が読み込み、発言に添える
  (画像 5 MB・PDF 20 MB・テキストはファイル 1 MB・5 万字まで、合計 30 MB)。種類は拡張子だけでなく中身でも確かめる
  (画像・PDF は先頭の印、テキストは UTF-8 として読めて NUL を含まないこと)。読めない・大きすぎる・中身が合わない添付はその旨だけを伝える。

## 8. 費用と上限

[組織キー予算](org-key-budget.md) (F18) の判定で行う (B4、2026-12-09)。この節は相談 API の側から見た形だけを書く。

- **起動前** (§6.1 の順番): 受付の控え → 受ける範囲 → 呼び出し先 → キーの後に、停止スイッチ → 止めた依頼者 → 依頼者の行
  (無ければ新しい依頼者の数が上限未満のときだけ作る) → 単価 → 必須の上限・各段の今日と今月・人と会社の同時セッション数。
  断れば止めた記録を残し、`402 budget_exhausted: <決まった文>` / `429 session_cap_reached: <決まった文>` / `403 consult_requester_blocked`。
  予約はしない。通ればセッションの metadata の `consult_api.org_budget` に予算の人と会社を書く (同時セッション数を数えるため)。
- **ターンごと**: 依頼者の行を引き直して予算の口 (meter) を作る。止めた依頼者・鍵が無いなどで引けなければ、決まった文だけを返して呼ばない。
- **API を呼ぶたび**: client が要求本文から最大の費用を見積もって予約し、応答の usage (その 1 回の分) で精算する。
  - 見積もり: 入力 (要求本文の文を今の推定の 2 倍、画像 1 枚 10,000、PDF 1 ページ 10,000 でページ数が分からなければ 100 ページ。
    文脈の上限 1,000,000 で抑える)、出力 (`max_tokens` 16,000 を全部)、道具 (Web 検索・Web 取得の `max_uses` を全部。Web 取得は
    `max_content_tokens` 10,000)、呼び出しの中で道具を回すたびの読み直し。単価は呼ぶモデルとサーバー側の切り替え先
    (`claude-opus-5-5`・`claude-opus-5`・`claude-opus-4-8`) の高い方。キャッシュは 5 分しか書かないので、書き込みは 5 分の単価で数える。
  - ターンの最初の呼び出しだけ、予算に収まらなければ道具の回数を半分ずつ減らした段 ((5, 5) → (2, 2) → (1, 1) → (1, 0) → (0, 0)) で
    予約する。決めた回数はそのターンの中では変えない (道具の定義を途中で変えない)。
  - 予約が通らなければ、そこでターンを止めて決まった文だけを返す (金額を出さない)。
  - 応答が得られない (通信の失敗・HTTP の失敗) 呼び出しは usage 無しで精算する (見積もり額のまま `estimated`)。ターンが例外で
    抜けても、精算していない予約はターンの終わりに同じく閉じる。
  - 実額が予約を上回ったら、見積もりの見直しのため警告をログに出す。
- 回数はターンの最初の予約で 1 回分。情報保護の判定で止めた発言も 1 回分として数える (費用 0。F5b)。
- OpenAI: Web 検索の回数に上限を付けられず、OpenAI の単価表 (`src/cost/price-table.ts`) も空なので、予約が通らず呼ばない (fail-closed)。
  単価の env (`CONCORDIA_CONSULT_OPENAI_*_USD_*`) は読まない。
- 事業者へ依頼者ごとの仮名の ID を送る (Anthropic `metadata.user_id`、OpenAI `safety_identifier`。§6.5)。
- 費用は組織キー予算の台帳 (`org_budget_ledger`) を正本にする。`cost_one_shot_calls` には書かない。
- 履歴の長さ: `CONCORDIA_CONSULT_HISTORY_MAX_TOKENS` (既定 60,000、§6.2)。
- 読むのをやめた env (設定されていれば起動時に警告だけ出す): `CONCORDIA_CONSULT_DAILY_TURN_LIMIT`・`_DAILY_USD_LIMIT`・
  `_SESSION_TURN_LIMIT`・`_SESSION_USD_LIMIT` (既定値 50 回・5 USD・30 回・3 USD は §5.4 の初期値と同じ。上限は WebUI で変える)、
  `CONCORDIA_CONSULT_BLOCKED_REQUESTERS`、`CONCORDIA_CONSULT_OPENAI_INPUT_USD_PER_MTOK`・`_CACHED_INPUT_USD_PER_MTOK`・
  `_OUTPUT_USD_PER_MTOK`・`_WEB_SEARCH_USD_PER_1K`。

## 9. CLI の相談から外したもの

- 相談の CLI 起動 (テンプレート・provider 直指定の両方)、相談専用の Claude 設定フォルダの準備・信頼の書き込み・ログインの確認
  (`consult-claude-login`)、起動後のログイン切れの見張り (`consult-startup-watch`)。
- 予算切れの中断からの `claude --resume` (相談部署は断る)。
- 対話セッションを別アカウントで起動する部品 (`separate-account-session-auth` / `-prepare`・`official-cli-executable`・
  spawner の `separateAccount`・`account: "separate"` の刻印)。呼び出し元が無くなったため外した。Lictor の変更も不要になった。
- CLI の相談のためだけにあった部品: Codex の相談の CODEX_HOME の準備 (`consult-codex-home`) とフック (`tools/consult-codex-hook.mjs`)、
  Codex に渡す取得の MCP (`tools/consult-fetch-mcp.mjs`・`src/consultation/consult-fetch-bridge.ts`) と HTTP の取得許可の確認、
  取得コマンドの判定 (`tools/consult-fetch-link-command.mjs`)、相談のフック (`tools/consultation-harness.mjs`)、
  claude の起動引数・役職フォルダの設定・信頼の書き込み・起動 env (`projectless-consult.ts`)、claude の許可
  (`consult-fetch-link.ts`)、テンプレート・effort・閉じ込めの引数 (`consult-model.ts`)。

## 10. やっていないこと・残るリスク・後続

- 有効なキーでの実機確認はしていない。確認はテスト用の fetch と、キー無し・仮のキーでの起動拒否まで。
- OpenAI Responses API の要求・応答の形は公式の資料での確認をしていない (Anthropic は claude-api スキルで確認)。このため既定で閉じる。
- サーバー側の Web 検索・取得は 1 回ずつの判定を通せない (Anthropic・OpenAI の側で実行される)。依頼本文と回答は判定を通す。
- 予算の途中停止 (`UsageBudgetGate`) はフックの道具の呼び出しで掛かるので、API の相談には効かない。起動時の予算の確認と、§8 の組織キー予算は効く。
  起動時の予算の確認 (月次予算・個人 AI 予算) は CLI のログを数えるため、相談 API のセッションは 0 として数えられる (B10 で外す)。
- Web 取得の `max_content_tokens` は文の中身だけにかかり、PDF などの文字でない中身にはかからない。取得した PDF が大きいと、
  1 回の呼び出しの実額が予約を上回りうる (台帳は実額で残り、警告がログに出る)。
- 部署の `consult_tools: all` は API の相談では何も広げない。
- 相談者ごとのデータフォルダ (`CONCORDIA_CONSULT_DATA_DIR`) は使わなくなった。
- 本社が作業領域 (プロジェクト・cwd・チームなど) を明示して相談部署で起動した場合は、相談ではなく通常の作業セッションとして CLI で起動する (従来どおり)。
- Slack からの相談 API の起動は無い (受付の控えを作る Slack の受け口が無い)。
- 後続 (L1): 公式 SDK (`@anthropic-ai/sdk`・`openai`) への移行。共有の node_modules を変えるため別のタスクにする。
- 後続 (L2): SDK の型・再試行・stream の helper を使い、fetch の手書き (`consult-api-http.ts`) を外す。
- 後続 (L4): 長い回答のための stream と `max_tokens` の見直し。

## 11. 受入条件

- 相談部署の admin spawn が `sessionSpawn` を呼ばず、`consult-api` のセッションを作って API を 1 ターン呼ぶ (`tests/projectless-consult-spawn.test.ts`)。
- 受付の控えの無い起動・控えと食い違う起動・使った控えの再使用は 403 `consult_intake_unverified`。本社の相談課は範囲の外の依頼者を
  403 `consult_requester_unverified`、子会社の相談課はその子会社の受付が確かめた組織外の依頼者を受ける。
- 止めた依頼者は起動で 403 `consult_requester_blocked`、動いている相談では定型文だけを返す。管理 API は管理トークンが要る。
- 情報保護の判定が無ければ 503 `consult_safety_unavailable`、キーが無ければ 503 で、API を呼ばない。
- OpenAI の経路は既定で閉じ、Astra の役職も Anthropic で動く。
- 本社の相談の Web 取得は `allowed_callers: ["direct"]`・`url_sources.client_tool_results: none`、子会社の相談には Web 取得が無い。
- 予約が通らない・費用を確かめられないときは API を呼ばない。呼び出しごとに予約と精算が 1 回ずつ。履歴は上限で古い方から落ち、添付は最新の発言だけに添える。
- 始めの通知が最初の回答より前に 1 度だけ出て、履歴には入らない。事業者へ仮名の ID を送る。
- 切り替えの後の送り直しで、最後の fallback より前の thinking・tool_use・対の無い server_tool_use が落ちる。
- 回答にキーが出ない。組織キー予算の台帳に呼び出しごとに 1 行残り、`cost_one_shot_calls` には書かない。人の発言だけで次のターンが進み、履歴が transcript から組み立てられる
  (`src/consultation/api/*.test.ts`)。
- 相談部署のセッションを `--resume` で再開しない (`src/control/budget-resume-launch.test.ts`)。
