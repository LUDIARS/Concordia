---
type: feature
title: "Session cost observability"
description: "Concordia が管理するセッションの token/cost を本社・子会社・Discord channel・provider・時系列・one-shot 単位で集計し、Web/API と日次予算 kill switch に公開する。"
service: concordia
domain: chat-platforms
tags:
  - cost
  - tokens
  - observability
  - timeseries
  - budget
  - api
status: implemented
updated: 2026-11-21
---

# Session cost observability

> 所属ドメイン: [`chat-platforms`](../domains/chat-platforms.domain.json)

## 目的

Concordia 自身が管理する agent sessions の context / token cost を、本社・子会社・Discord
channel・provider・時刻 bucket ごとに可視化する。別サービスが push する `/v1/cost-feed` とは
別系統で、Web の cost page と Discord monitor の集計元になる。

HTTP 境界は [`src/api/cost.ts`](../../src/api/cost.ts)、route 配線は
[`src/api/register-cost.ts`](../../src/api/register-cost.ts)。
時系列の累積差分集計は
[`src/cost/usage-timeseries.ts`](../../src/cost/usage-timeseries.ts)、sample 起点 overview は
[`src/cost/sample-overview.ts`](../../src/cost/sample-overview.ts) が担当する。

## overview

`GET /v1/cost/overview` は `{ windows, channels }` を返す。

- `windows.daily`: local midnight から現在までの本社・子会社別 token 使用量と日次 budget。
- `windows.weekly`: 直近 7 日相当の本社・子会社別 token 使用量。
- `channels`: active session の Discord channel、provider、現在 context tokens、累積 cost tokens。

overview source は runtime 配線で `live` または `samples`。`live` は provider logs を memoized
reader で読む。`samples` は `cost_usage_samples` の累積値の正の差分を集計する。子会社 ID が
既知一覧に無い sample は子会社集計へ入れず、`subsidiary_id` が無い sample は本社へ入れる。

## provider 別の usage source

### Gemini（Antigravity CLI）

Actio: `actio:e586d21d-5b1b-465b-b936-bbec404b10a5`。価値は `UX-CC-W4`（利用量と上限の判断）と `UX-CC-W8`（AI 予算の残量）。`src/cost` の観測層が集計を、セッション登録側が Lictor の会話対応を、各予算が計上済みの状態を所有する。

- **C-1 `decodeAgyGeneration(data)`**。`gen_metadata` の `ChatModelMetadata.usage` は未キャッシュ入力 `.1.4.2`、キャッシュ読み取り `.1.4.5`、思考込み出力 `.1.4.3` を別々に持つ。思考 `.1.4.9` と回答 `.1.4.10` は出力の内訳。モデルは `.1.19`、キャッシュ書き込み `.1.4.4` は別指標として集計対象外。対応は `agy.exe` の Protobuf 定義と既存の隔離検証 DB の数値（出力 19 = 思考 17 + 回答 2）で確認した。
- **C-2 `agySessionGenerations(generations,start,end)`**。Cc の provider `antigravity-cli` に対し、Lictor が起動固有ログ・cwd・presence で確定した会話 ID をセッションに保存する。対応する起動区間の生成だけを帰属させる。会話 ID を検証して正規の `conversations` 直下から読み、古いセッションで対応を取得できない場合は未計測とする。
- **C-3 `accumulateAgyUsageWindows(generations,windows)`**。生成開始時刻（無ければ関連 step の作成時刻）で半開区間に配分する。時刻を取れない行はセッション・期間別計上から省く。トークン値は Discord コストチャンネル、コストレポート、セッションのコスト、Web の使用量時系列、拠点の週間集計、月次・日次予算に使う。

SQLite は worker thread で読み取り専用の WAL スナップショットを取得する。生成メタデータと step メタデータだけを読み、直近 2,048 行、1 行 2 MiB、全体 64 MiB を上限とする。主 DB と WAL の更新時刻・サイズで再読を判定し、失敗した取得は次回に再試行する。上限を超える間隔で増えた場合は過少計上になり得る。

全体の日次予算は会話 DB ごとの `gen_metadata.idx` を前回位置として保ち、初回は位置だけを保存する。2 回目以降は位置より新しい行の消費を当日の観測として一度だけ加える。再試行時は保存済みの位置から続ける。

Neon と Argon のセッション USD は [Google Gemini Developer API の Standard 料金](https://aistudio.google.com/docs/pricing#gemini-4-neon)による換算値。Antigravity の実請求額はこの集計の対象外。価格表にないモデルはトークンを計上して単価不明として表示する。

利用枠 (2026-11-21 neco 指示「Neon の週間使用量みたいなやつがコストに出ない」): Codex・Claude Code と同じく、Gemini の 5H / 週間の残量とリセット時刻をコスト面に出す。2026-12-06 以降は Discord/Slack には出さず、ローカル保存・WebUI・本人のモデル選定にだけ使う (下の「残量・費用の表示先」)。

- **C-4 `parseAgyUsageOutput(stdout,fetchedAt)`** (`agy-usage.ts`)。`agy -p /usage` のタブ区切り出力 (グループ・枠名・残り %・リセット ISO 時刻) を読む。`Gemini Models` の `Weekly` / `Five Hour` を全体枠、それ以外 (`Claude and GPT models`、`Gemini 4 Argon` のモデル別週間枠など) を別枠として持つ。使用率は 100 − 残り。読めない行は捨て、1 行も読めなければ null。コスト本文の Gemini 節は `agy-usage-lines.ts` が Codex / Claude Code と同じ書式 (5H・週間リミット残とリセット、別枠は併記) で描き、取れなければ「取得失敗」と出す。
- **C-5 `fetchAgyUsage()`** (`agy-usage-fetch.ts`)。agy を shell を通さず一時ディレクトリで起動する (Git Bash は `/usage` をパスに書き換えるため)。実行ファイルは Lictor と同じく `LICTOR_AGY_BIN` > `%LOCALAPPDATA%/agy/bin/agy.exe` > PATH の `agy`。`codex-rate-limits` と同じく 4 分のキャッシュ・同時取得の束ね・一時的な失敗では 30 分以内の直近の成功値を返す。API キー接続 (exit 2、アカウントの枠が無い) と出力形式の変化は直近値で隠さず null。
- 全体枠は limit sampler が provider `antigravity-cli` として記録し、Web の「Provider 利用制限」グラフに Gemini として出る。

[`src/cost/log-usage.ts`](../../src/cost/log-usage.ts) が provider ごとに一次ソースを選ぶ。

- `claude-code` / `codex-cli`: ローカルの JSONL (`~/.claude/projects` / `~/.codex/sessions`)。
- `codex-sdk` (Satelles): rollout JSONL を書かないので、transcript frame の `codex_usage`
  payload (`transcript_logs`) が唯一の一次ソース。frame の値は turn 単位ではなくスレッド
  累積なので、同一 thread 内では合算せず最大値を採る (`codex-cli` の `total_token_usage` と
  同じ扱い)。1 セッションが複数 thread を持ち得るため、thread ごとの最大値を thread 間で
  合算する。frame ソース (`UsageFrameSource`) を渡されない呼び出しでは「計測不能」= `null`。
- 上記以外 (`gemini-cli` / `local-llm` / `unknown`): 未計測 (`null`)。

### セッション ↔ transcript の対応付け

JSONL を読む provider (`claude-code` / `codex-cli`) では、どのファイルがそのセッションの
ものかを `resolveSessionTranscript` (`src/cost/log-usage.ts`) が唯一の経路として決める。
判定材料は **Lictor が報告した `transcript_path` だけ**で、開始時刻の近さ・cwd 一致・
mtime といった推測は行わず、フォールバックも持たない。報告値は登録 API 由来なので、
provider の正本ルート (`~/.claude/projects` / `~/.codex/sessions`) 配下に symlink 解決後の
実体があるものだけを受け付ける (`resolveTrustedTranscriptPath`)。

報告が無い / 正本ルート外を指す場合は `null` = 推定不能とし、他セッションのログで
埋め合わせない。推測を残していた頃は排他が無いため複数セッションが同一ファイルを掴み、
コンテキスト占有が他人の値になっていた (2026-09-07 実測で claude-code 148 本中 18 本が
誤り。詳細は
[problem log](../plan/problem_logs/2026-09-07-context-estimate-transcript-misattribution.md))。
context 推定 (`context-estimate`) と cost 系 cache (`session-cost` / `session-usage-cache` /
`windowed-usage` / `windowed-usage-cache` / `channel-cost-cache`) は全てこの関数を通す。

### オーバービューの週間残量

Actio `actio:96758f69-0691-4cb9-87e6-df9dfc1d097a`。運用担当が次に使える AI を選ぶとき、
`/control` の「AI 残量」で ChatGPT・Claude・Gemini・Grok の週間残量を比較する
（`UX-CC-W4`）。週間観測とサンプルは observability が所有し、管制画面は読み取り専用で表示する。

- **CC-COST-QUOTA-INV-01** 週間残量は観測済みの週間利用率を 100 から引き、小数第 1 位に丸め、
  0〜100 に収める。期限切れ・欠損は未計測として扱う。
- **CC-COST-QUOTA-INV-02** Grok CLI の `GROK_HOME`（未設定時は `~/.grok`）の
  `logs/unified.jsonl` 末尾最大 2 MiB から週間クレジット観測を読む。利用率はログの 0〜100 の値。
  期限は `currentPeriod.end` が優先で、欠損時は `billingPeriodEnd` を使う。
- `GET /v1/cost/limits/latest` は保存済みの直近サンプルを固定順の 4 件で返す。
  Grok は保存値より新しい観測をログから補い、サンプラーの次回実行を待たずに表示できる。
- パネルには週間残量の横バー、プラン、週間リセット日時、更新ボタンを表示する。
  20% 以下は警告色、5% 以下は危険色。未計測は空バーで示す。開閉は画面内で完結する。

### 残量・費用の表示先 {#SPEC-COST-WEBUI-ONLY}

**残量・費用は WebUI で見る。Discord/Slack に投稿しない (neco 決定 2026-12-06)。**
**本社ホストは運営者本人の個人契約。残量は本人のモデル選定にだけ使い、Discord/Slack に投稿しない。**

- Discord の cost チャンネルへの投稿・編集と、Slack の cost Canvas は撤去した。チャンネル自体の管理 (layout) は残す。
- Concordia モニター (monitor チャンネルの状態メッセージ) からも組織別コスト (本日・週間) とチャンネル別のコンテキスト / コスト行を外した。
  セッション一覧・進捗・G&G の表示は残す。
- 残量・費用の通知も出さない: 活動チャンネルへの上限接近通知 (5H 80%・モデル別週間枠 80%)、セッション終了時のチームコスト報告 (teams.md)。
- チャットに残る返答からも数値を外す: セッション状態カードの想定コストと Anatomia キャッシュの節約額・費用、`/budget` の返答 (管理者に問い合わせる案内だけ)、
  モデル選定カードの根拠 (残枠比・Fable 枠の有無)。
- 見る場所は Concordia の WebUI: コスト画面 (`/v1/cost/overview`・`/v1/cost/timeseries`・`/v1/cost/limit-timeseries`)、
  管制画面の利用枠パネル (`/v1/cost/limits/latest`)、チームのコスト画面、組織キー予算の画面。
- 取得 (codex app-server・`agy -p /usage`・Grok のログ) とローカルの `cost_limit_samples` への保存、プロセス内のモデル選定での利用は残す
  (本人のセッションの選定に使う。他人起点の処理に残量を使わせない制限は別タスク)。
- Claude の利用枠は、Claude Code の資格情報ファイルを読んで内部用の使用量 API を叩く経路を 2026-12-06 に撤去した (別アカウント方針レビュー C1)。
  組織キーの API レート制限は個人契約の 5H / 週間枠に換算しない。`cost_limit_samples` に残った旧 Claude (`claude-code`) の保存値は API に出さず、DB 起動時に消す (federation-link.md SPEC-FED-SITE-USAGE の 4)。
- 本人の端末で、本人が操作している公式 Claude Code の `statusLine` JSON からのみ、5H / 週間枠を明示 opt-in で受け取れる。資格情報・プロンプト・アカウント識別子を読まない。組織や他人の起動、モデル選定には配線しない。
- 新しい保存元は `claude-owner-statusline-v1` として旧データから分離する。観測を受け取った時刻を使い、同一値の再描画や読み直しで鮮度を更新しない。現在値は 30 分超・期限切れ・欠損なら未計測。本人向けの履歴だけ 90 日保持する。
- 本人表示用の別キーと直接 loopback を要し、公開 SSO・プロキシ・共有キャッシュ・他サービス・他端末には渡さない。未設定時は従来どおり未計測。`/limits/latest` の provider 名と `/limit-timeseries` の表示名は `claude-code` のまま。
- 例外 (K.M. さん 2026-12-12「全部」「進めて」、使用量ウィジェットの修理): 本人の iPhone ウィジェット向けブリッジ
  (下の SPEC-COST-WIDGET-BRIDGE) だけは、本人表示用の鍵を付けて Claude の本人の週間残量を受け取り、本人の端末へ返してよい。
  経路は tailnet 内の Tailscale Serve だけで、この PC の持ち主と同じ Tailscale ログインにだけ答える。返すのは週間残量の % と時刻だけ。
- 撤去前に投稿済みのメッセージ (cost チャンネルの本文、活動チャンネルの通知、チームのコスト報告、予算の DM、Slack の cost Canvas) は
  コードでは消さない。運用作業は federation-link.md の SPEC-FED-SITE-USAGE-CLEANUP に従う。

`codex-sdk` の frame ソースは session 終了時のレポート生成経路 (`runSessionEndFlow` →
`generateReport` の `usageFrames`) にのみ配線済み — `DELETE /v1/sessions/:id` と
`POST /v1/admin/stop-session/:id` の両方が `transcript_logs` repo を渡す。
それ以外の経路は frame ソースを持たないため `codex-sdk` を未計測扱いにする (既知の範囲)。
表れ方は 2 通りある。

- `null` (計測不能として行/バッジを省く): 状態カード / chat read model
  (`getSessionStatusSnapshot` の cost badge)、`POST /v1/reports/:id/regenerate`。
- `0` (合算時に 0 トークンとして畳む): channel cost・usage sampler・子会社 budget
  (`readSessionUsage(s)?.total ?? 0` 経路)。

frame は新しい順に上限 (既定 500) まで読む。累積値は新しいほど大きいので現行 thread の
最大値は必ず窓に入るが、usage frame が上限を超える長大セッションでは古い thread が
窓から落ちて過少計上になり得る (概算表示なので許容)。

### 本人のウィジェット向けブリッジ {#SPEC-COST-WIDGET-BRIDGE}

本人の iPhone のウィジェット (Scripting アプリ) に、AI の週間残量・Actio の本人の作業中/未着手・Memoria の保存済み要約を返すほか、本人の入口としてタスク登録・指示出し・稼働中セッションへの追加指示を受け付ける (`spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md` 段 3、CC-UL-INV-11〜14)。

- プロセス: Excubitor の catalog `concordia-widget-bridge` (`tools/widget-bridge.mjs`)。待受は loopback だけ。port は catalog が正本 (`17643`)。
- 入口: 既存の Tailscale Serve (tailnet 内だけ、Funnel なし) の経路がこの port へ転送する。新しい入口は作らない。
- 資格情報: `CONCORDIA_WIDGET_CALLER_TOKEN` (32 文字以上の共有秘密、Excubitor Vault から `concordia` と `concordia-widget-bridge` の 2 サービスだけに紐付け)。起動時に env から取り出して消し、子プロセス (`tailscale` 等) へ渡さない。DB・KVS 資格情報は渡さず、届いても入口で捨てる (`src/db/credential-distribution.ts`)。
- 認証:
  - 全 GET (`GET /cc-ai-usage`, `GET /ludiars-dashboard`, `GET /cc-entry`): Tailscale Serve が付ける `Tailscale-User-Login` がこの PC の持ち主 (`tailscale status --json` の Self、または env `CC_WIDGET_LOGIN`) と一致する要求にだけ答える (不一致・欠落は `403`)。持ち主が分からなければ起動しない。
  - 全 POST (`POST /cc-task`, `POST /cc-instruction`, `POST /cc-session-input`): `Tailscale-User-Login` の一致に加え、端末の鍵 (`Authorization: Bearer <端末の鍵>`) が必須。ブリッジは本文上限 16 KiB (`16384` bytes)・JSON オブジェクト検証のあと、`Authorization: Bearer` を `x-concordia-owner-device` に載せ替え、`x-concordia-widget-caller` を添えて Concordia の `/v1/owner-entry/*` へ転送する。端末の鍵は保存もログもしない。全応答に `Cache-Control: no-store`・`X-Content-Type-Options: nosniff` を付与する。
- 端末の鍵管理: WebUI `/control` (または管理トークン付きで `GET /v1/owner-device-keys`・`POST /v1/owner-device-keys`・`POST /v1/owner-device-keys/:id/revoke`) で端末ごとに発行・失効する。DB には SHA-256 ハッシュのみ保存し、平文は発行応答で 1 回だけ返す。有効な鍵が 0 本のあいだは POST を全て `403` で拒否する (GET は継続)。
- 下流: `CONCORDIA_URL` / `ACTIO_URL` / `MEMORIA_SERVER_URL` (Excubitor が注入、loopback だけ)。`GET /cc-ai-usage` と `GET /ludiars-dashboard` は Concordia へ `CONCORDIA_OWNER_CLAUDE_VIEW_TOKEN_FILE` の鍵を付ける (上の例外)。鍵が無ければ Claude だけ未計測になる。
- べき等性 (CC-UL-INV-12): 全 POST は `request_id` (UUID v4 推奨) が必須。同じ `(endpoint, request_id)` を再送するとタスク作成・司令塔起動・セッション入力を増やさず、最初の応答をそのまま返す。タイムアウト等で結果が分からないときは **同じ `request_id` で再送** する (新しい UUID を振り直さない)。
- iPhone 側のスクリプトはリポジトリの外 (本人の端末) にある。

#### 読み取り口 (既存 + 選択肢)

1. `GET /cc-ai-usage`: 4 社の週間残量と計測時刻。
2. `GET /ludiars-dashboard`: 残量・Actio 最大 4 件・Memoria 要約 220 文字 (各節は独立に `unavailable`)。
3. `GET /cc-entry`: 入力フォームの選択肢 (登録プロジェクト・active な持ち主本人のセッションのみ・司令塔)。子会社・相談 API・別アカウント・非 active のセッションは含まれない (CC-UL-INV-14)。

要求ヘッダー (Tailscale Serve 経由では Serve が自動付与):

```http
GET /cc-entry HTTP/1.1
Tailscale-User-Login: owner@example.com
```

応答例 (`200 OK`):

```json
{
  "projects": [
    { "code": "Cc", "project": "Concordia" }
  ],
  "sessions": [
    {
      "session_id": "lictor-11111111-2222-3333-4444-555555555555",
      "project": "Cc",
      "title": "段 3 実装",
      "provider": "claude-code",
      "branch": "feat/owner-widget-entry"
    }
  ],
  "commanders": ["claude", "neon"]
}
```

#### 書き込み口 (すべて `Authorization: Bearer <端末の鍵>` 必須・本文上限 16 KiB)

1. `POST /cc-task` — Actio タスク登録 (種類が実装なら実装カード `owner-task` も同時作成)

要求例:

```http
POST /cc-task HTTP/1.1
Content-Type: application/json
Authorization: Bearer <端末の鍵>
```

```json
{
  "request_id": "550e8400-e29b-41d4-a716-446655440000",
  "project": "Cc",
  "title": "ウィジェットからのタスク登録テスト",
  "body": "受け入れ条件と背景を記載する。",
  "kind": "実装",
  "due_at": "2026-12-25T09:00:00+09:00"
}
```

- `kind` は省略可 (既定 `"実装"`)。`"実装"` / `"implement"` / `"implementation"` / `"feature"` のとき `owner-task` 提案も作成し、`proposal_id` を返す。
- `due_at` は省略可 (`null` またはオフセット付き ISO 8601 日時)。

応答例 (`201 Created`):

```json
{
  "ok": true,
  "request_id": "550e8400-e29b-41d4-a716-446655440000",
  "reference": "actio:8c9ecbd0-63c1-4bc0-8ba2-16dd510d3722",
  "project": "Cc",
  "repo_path": "E:/Document/Ars/Concordia",
  "kind": "実装",
  "status": "open",
  "proposal_id": "lp_0123456789abcdef"
}
```

2. `POST /cc-instruction` — 実装指示出し (提案作成または `task_reference` の提案を使用して即起動)

要求例:

```json
{
  "request_id": "660e8400-e29b-41d4-a716-446655440001",
  "project": "Cc",
  "text": "設計書に沿って段 3 を実装する。",
  "task_reference": "actio:8c9ecbd0-63c1-4bc0-8ba2-16dd510d3722",
  "stages": ["design", "implement", "refute"],
  "commander": "neon"
}
```

- `task_reference` は省略可 (指定時は一致する `owner-task` 提案を再利用し、無ければ新規作成)。
- `stages` は省略可 (既定 `["design", "implement", "refute"]`。空配列・未知工程名は `400`)。
- `commander` は省略可 (既定 `"claude"`。`"claude"` または `"neon"`)。
- 起動したセッションは本人の券 (`issued_via="widget-instruction"`, `evidence="widget-caller+owner-device"`) により `launch_origin="self"`・`metadata.owner_entry="widget"` となる。

応答例 (`200 OK`):

```json
{
  "ok": true,
  "request_id": "660e8400-e29b-41d4-a716-446655440001",
  "status": "launched",
  "proposal_id": "lp_0123456789abcdef",
  "ticket_id": "ot_aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee",
  "launch_origin": "self",
  "owner_entry": "widget",
  "session_id": null,
  "spawn_id": "99999999-aaaa-bbbb-cccc-dddddddddddd",
  "replayed": false
}
```

3. `POST /cc-session-input` — 稼働中の本人セッションへの追加指示 (`source="owner-widget"`)

要求例:

```json
{
  "request_id": "770e8400-e29b-41d4-a716-446655440002",
  "session_id": "lictor-11111111-2222-3333-4444-555555555555",
  "text": "まず型チェックを通してから PR を出してください。"
}
```

応答例 (`200 OK`):

```json
{
  "ok": true,
  "request_id": "770e8400-e29b-41d4-a716-446655440002",
  "session_id": "lictor-11111111-2222-3333-4444-555555555555",
  "source": "owner-widget",
  "ts": 1797600000
}
```

#### エラー一覧 (iPhone スクリプト側での判定用)

| HTTP | `error` (および `reason`) | 意味・iPhone 側の対処 |
|---|---|---|
| `400` | `invalid_json` | 要求本文が JSON オブジェクトでない |
| `400` | `invalid_owner_entry_task` / `invalid_owner_entry_instruction` / `invalid_owner_entry_session_input` | 必須項目欠落・`request_id` が UUID でない・文字数超過・未知フィールド |
| `400` | `invalid_launch_proposal_input` | `stages` が空配列または未知工程名、`commander` が `claude`/`neon` 以外 |
| `400` | `unknown_project` | 未登録のプロジェクトコード |
| `403` | `forbidden` | `Tailscale-User-Login` がこの PC の持ち主と一致しない |
| `403` | `owner_device_key_required` | `Authorization: Bearer <端末の鍵>` が欠落または形式不正 |
| `403` | `owner_device_key_rejected` (`reason`: `no_active_keys` / `missing` / `invalid` / `revoked`) | 端末の鍵が未発行・不一致・失効済み。WebUI `/control` で鍵を再発行する |
| `403` | `session_not_owner_personal` | 指定セッションが子会社・相談 API・別アカウント等のため送信不可 |
| `404` | `not_found` / `session_not_found` | 未知のパス、または対象セッションが存在しない |
| `409` | `session_not_active` / `session_not_connected` / `launch_proposal_state_conflict` | セッションが非 active・WS 未接続、または提案が `dismissed`/`expired` |
| `413` | `payload_too_large` | 要求本文が 16 KiB (`16384` bytes) を超えている |
| `502` | `launch_failed` (または起動エラー文字列) | 司令塔の起動に失敗 (`status: "launch_failed"`) |
| `503` | `widget_entry_unconfigured` / `unavailable` / `actio_task_store_unavailable` / `owner_ticket_unavailable` / `owner_device_key_unavailable` | ブリッジまたは Concordia のトークン未設定・下流停止・DB 障害 |

## 時系列

`GET /v1/cost/timeseries` は `since`（epoch 秒、既定 24 時間前）と `bucket`（秒、既定 600）を
受ける。各 bucket は distinct sessions、context token snapshot の合計、session ごとの累積
`cost_tokens` の正の差分 `spentTokens` を持つ。各 session の初回 sample は baseline とし、
過去累積を初回 bucket へ計上しない。provider 別配列も同時に返す。

`GET /v1/cost/limit-timeseries` は `since`（既定 7 日前）以降の保存 sample に現在取得値を
加え、provider の rate-limit 使用率と reset 時刻の系列を返す。

**CC-COST-LIMIT-HISTORY-90D:** Memoria の残量グラフの3ヶ月表示（90日）を支えるため、
`cost_limit_samples` は直近90日を保持する。保持・削除の所有者はCcの既存limit samplerであり、
他サービスに履歴の複製を持たせない。観測済みの値だけを返し、すでに削除された履歴は補わない。
トークン利用量の `cost_usage_samples` は従来どおり60日保持とする。

sample 保存時は、provider が観測した利用率だけを記録し、欠けた枠を過去の sample から
補完しない。利用率を 1 つも観測できなかった provider は記録しない。一時的な取得失敗には、
各 provider の取得層が直近の成功値を最長 30 分返すことで対応する。

## one-shot calls

長寿命 session 外の LLM 呼び出しは `/v1/cost/one-shots` で記録・参照する。

- `POST`: `service`、`provider`、`prompt` 必須。status は `ok/error/timeout`、それ以外は
  `unknown`。input/output/total tokens、USD cost、command/model/cwd、metadata を保存する。
- `GET`: `limit` 既定 100 と `since`（epoch milliseconds、既定 24 時間前）を受け、recent
  calls と service/provider 別 summary を返す。recent calls は prompt 本文を含めず、
  `promptChars` に本文の Unicode code point 数を返す。

prompt はコスト記録のため永続化するが、一覧応答には含めない。secret や個人データを prompt へ
含めない。

## 日次 budget

`GET /v1/admin/cost-budget` は設定値、当日 tokens、blocked、date を返す。
`PUT /v1/admin/cost-budget` は有限 number の `daily_token_budget` を設定し、`0` は無効化。
admin path は app の admin auth middleware 配下にある。

budget 超過時の dispatch 停止は runtime の `costStatus.blocked` を各 chat/delegation 経路が参照して
実施する。本 API は状態の設定・表示面であり、個々の kill-switch 判定を再実装しない。

### 旧の予算との関係

個人の AI 予算・月次予算・子会社の日次 budget は外した (2026-12-09、[組織キー予算](./org-key-budget.md) §11.1 の B10)。
全体の日次 budget は本機能が持ち続ける。個人契約を含む全体の消費 (運用者本人の記録) を見て、超えたら Concordia 発の命令を止める。
子会社の受付 (`src/subsidiary/gate.ts`) の判定には使わない (他人の起動の判定には使わない。[組織キー予算](./org-key-budget.md) §2)。
組織名義の API キーの使用の上限は [組織キー予算](./org-key-budget.md) が持つ。

## 永続データ

実装上の主な table は `cost_daily_usage`、`cost_log_seen`、`cost_usage_samples`、
`cost_limit_samples`、`cost_one_shot_calls`。DDL の正本は
[`src/db/schema.ts`](../../src/db/schema.ts)。

## 制約

- 時系列の negative delta は provider counter reset とみなし 0 に切る。
- live overview は同期 log I/O を含むが、session/window と channel reader の cache で再読を抑える。
- `overviewSource` は public query では切り替えず、bootstrap の配線で決まる。
- `/v1/cost-feed` の cross-service 集計は本機能の session cost と混同しない。

## 関連

- [data/schema.md](../data/schema.md)
- [setup/observability.md](../setup/observability.md)
- [setup/config-reference.md](../setup/config-reference.md)
- [subsidiary delegation](./subsidiary-delegation.md)
