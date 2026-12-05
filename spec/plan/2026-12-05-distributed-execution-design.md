---
type: plan
title: "Concordia 分散実行・中央指令管制 — 設計案 v0.3 とレビュー"
service: concordia
domain: governance
status: draft
tags:
  - design
  - review
  - governance
  - terms
  - discord
  - harmonizer
related:
  - plan/2026-12-05-owner-authority-review.md
  - ux/product.md
  - feature/staff-roster.md
  - feature/participants.md
updated: 2026-12-05
---

# Concordia 分散実行・中央指令管制 — 設計案 v0.3 とレビュー

## この文書について

neco が書いた設計資料「Concordia（Cc）分散実行・中央指令管制 設計資料 v0.1」(2026-12-05) を土台に、同じ日の現在地レビュー ([2026-12-05-owner-authority-review.md](./2026-12-05-owner-authority-review.md)) と、公式 Discord プラグインを複数人で使う検討を統合した。

- 第 1 部は統合した設計案 (v0.2)。v0.1 の決定・構成・型はそのまま残し、レビューで足したものに **【追加】**、書き換えたものに **【変更】** を付けた。
- 第 2 部は v0.1 へのレビュー。各指摘が v0.2 のどこに入ったか、入れずに neco の判断に残したものはどれかを書いた。
- 第 3 部は、第 2 部の D1〜D6 への neco の決定 (2026-12-05) と、それを受けた作り替えの設計。実装は MELPOT で行うので、ここでは設計までにとどめる。
- 状態: LLM が作成した draft。neco の v0.1 の決定事項を除き、人間の承認は無い。規約の読みは文言の読み取りで、法的助言ではない。現行コードへの実装・差分検証はしていない。

---

# 第 1 部 統合した設計案 (v0.2)

## 1. 方針と決定事項

**共有するのはタスクであり、個人の AI 契約枠ではない。** (v0.1)

- Discord の AI 事業者公式プラグインを採用しない。Cc の Bot を中央に集約し、既存の認証・許可機構を活用する。(v0.1)
- Personal Runner を別製品として新設せず、Cc-Worker を個人実行基盤として拡張する。(v0.1)
- Cc を汎用指令管制に発展させ、登録済み Worker・API・Webhook 等に型付き指令を配送する。(v0.1)
- Actio はタスク管理、Lictor は AI セッション管理を継続する。AI 認証は公式ランタイムに委任する。(v0.1)
- 個人契約を中央管理・共有・転用しない。組織起点の無人処理は、許可された法人契約、公式 API またはローカル LLM へ分離する。(v0.1)
- **【追加】 会話も同じ原則に従う。** 他者が Discord に書いたことは、本人の AI への「入力」であって「命令」ではない。本人が採ったものだけが本人のセッションに入る。本人の AI の出力は、本人が決めた範囲で Discord に共有する (第 4 章)。
- **【追加】 中央の Cc は AI を呼ばない。** Cc (Control Plane) 自身の処理は決定的な処理に限る。要約などで AI が要るときは法人実行ドメインの Worker に指令として出す。個人の契約枠で中央の処理を動かす経路を作らない。

### 全体構成

```mermaid
flowchart TD
  B[Discord / Slack / Web / API] --> C[Cc: Identity / Permission / Dispatcher]
  A[Actio: タスク管理] <--> C
  C --> R[Endpoint Registry]
  R --> W1[個人Aの Cc-Worker]
  R --> W2[個人Bの Cc-Worker]
  R --> W3[法人Worker / 登録済みAPI]
  W1 --> L1[Lictor / 公式CLI]
  W2 --> L2[Lictor / 公式CLI]
  L1 --> P1[本人のAI契約]
  L2 --> P2[本人のAI契約]
  W3 --> P3[法人契約 / API / ローカルLLM]
  W1 -. 本人が決めた範囲の共有 .-> C
  W2 -. 本人が決めた範囲の共有 .-> C
```

| 層 | 責務 |
|---|---|
| Cc / Control Plane | Bot、本人識別、認可、指令配送、監査。**【追加】 AI は呼ばない。他者の入力は「保留中の入力」として持ち、本人の Worker へ通知する** |
| Actio / Task Plane | GitHub 連携、優先順位、担当・取得・進捗管理 |
| Cc-Worker / Execution Plane | 本人の実行判断、タスク処理、停止、結果報告。**【追加】 本人の AI 実行認可を発行・保持する唯一の場所。共有する出力の選別と伏せ字** |
| Lictor / Session Plane | 起動、継続、セッション協調、出力取得 |
| Provider Adapter / Transport | 公式 CLI、App Server、ACP、許可された PTY 操作 |

**【追加】 Cc-Worker の出発点**: 今の Cc に「Cc-Worker」という単位は無い。近いものは 2 つある。

- 連合の拠点 (`src/federation/`): 拠点から本社へ外向きに接続し、型付きフレーム、seq 付きの outbox、ack、トークン照合、既定 OFF を備える。Pull 型・型付き指令の土台として使える。
- 同じホスト内のワーカー (`src/control-worker.ts` ほか): `src/shared/worker-lease.ts` の lease と fencing token を持つ。

ただし連合の拠点は「本社に従う実行先」として作られ、単位は人ではなく拠点である。Cc-Worker にするには、単位を人に変え、本社からの指令を「本人が許した範囲でだけ実行する」形に格下げする必要がある (第 2 部 R2)。

## 2. Lictor / PTY と公式アダプター

両者は排他ではない。Lictor の内部で Transport を選択する。公式の構造化インターフェースを自動化の第一選択にし、PTY は対話用途および許可が確認できる操作に限定する。(v0.1)

| 項目 | Lictor / PTY | 公式アダプター |
|---|---|---|
| 制御 | 端末入出力・Hook・Transcript | 公式 CLI / ACP / App Server 等 |
| 状態取得 | 画面・ログの解釈 | 構造化イベント（対応時） |
| 対話 | 得意 | 実装依存 |
| 自動化 | UI 変化、状態誤認に注意 | 契約・仕様の範囲で安定 |
| 承認・復旧 | 対話状態の確認が必要 | 実行 ID やイベントを利用可能 |
| 規約 | PTY 自体は違反とは限らない | 公式方式でも用途の制限あり |

公式方式で拒否された操作を PTY で迂回しない。認証情報の抽出・再利用、非公式推論 API 化は行わない。(v0.1)

**【追加】 起動時の権限の既定**

- Worker が CLI を起動するとき、権限を外す引数 (`--dangerously-skip-permissions`、Codex の `--sandbox danger-full-access --ask-for-approval never`) は既定で付けない。付けるのは本人が Worker の設定で、プロジェクトと期限を指定して許したときだけにする。
- Lictor が子プロセスへ環境変数をほぼすべて渡す今の動き (`lictor/src/wrap.ts:702-713`) を、Worker 経由の起動では許可した名前だけに絞る。
- 自由記述の CLI 引数と cwd を受ける起動フォーム (Discord のコントロールパネル) は、Capability の入力スキーマに置き換える。
- **【追加】 認証情報を読まない**: `~/.claude/.credentials.json` を読んで内部 API で使用量を取る処理 (`src/auth/anthropic-oauth-usage.ts`) は、「認証情報の抽出・再利用をしない」に反するので廃止する。使用量は公式 CLI の表示か Console の API で取る。

## 3. AI 事業者別の運用方針

| 事業者 | 推奨接続方式 | 個人契約の自動化に関する確認事項 |
|---|---|---|
| OpenAI | Codex App Server / 条件に合う SIWC | 本人起点、外部アプリの適格性、バックグラウンド認可、第三者代理処理の禁止 |
| Anthropic | 未改変の Claude Code / `claude -p` | 公式の自動化と個人契約の利用条件、外部製品への組み込み条件を区別 |
| xAI / Grok | Grok Build の公式 CLI / ACP | ヘッドレス・ACP の契約枠と利用範囲を確認 |
| Google | Antigravity 公式 CLI / ACP | 公式ランタイムを維持し、個人契約の対象機能・制限を確認 |

(v0.1。OpenAI・xAI・Google の行はこのレビューで一次情報を確かめていない。第 2 部 R9)

全社共通の設計制約: 認証情報の他人への共有、契約枠のプール・上限回避、非許可の推論プロキシを禁止する。公式 API による組織利用も各社の契約・データ取扱条件に従う。(v0.1)

公式 CLI で自動化が可能であることと、特定の個人契約で組織的に利用できることは別問題。Provider Policy では、プラン・認証方式・実行形態まで確認できたものだけ許可する。未確認時は停止する (Fail Closed)。(v0.1)

**【追加】 Anthropic の行で確かめた文言** (原文は現在地レビューの付録)

- 個人向け規約: 認証情報を共有せず、「アカウントを他人が使える状態にしてもならない」。API キー経由か明示的に許された場合を除き、bot・スクリプトなどでの自動アクセスを禁じる。
- 利用ポリシー: 「consumer subscription 経由でリクエストを流すサービス」を禁じる。
- Claude Code の法務ページ: 第三者開発者が利用者に代わって Free / Pro / Max / Ultra の認証情報でリクエストを流すことを認めない。一方で「エンドユーザーが自分の Claude サブスクリプションで、改変していない Claude Code バイナリにサインインすること」は妨げない。Pro / Max / Ultra の利用上限は「通常の個人利用」を前提にする。
- Claude Code の認証文書: `claude setup-token` を「CI パイプライン、スクリプト」向けに案内する。ただし規約の「明示的に許す場合」に当たるとは書いていない。
- Commercial Terms: API キーで自社の顧客・エンドユーザー向けの製品を動かすことを許す。法人実行ドメインの Anthropic 接続は、Console の API キー (Commercial Terms) を第一候補にする。Team / Enterprise の席は人に付くので、無人の法人 Worker に席のログインを使わない。

## 4. 【追加】 Discord の扱い: 入力と共有の場

v0.1 は公式プラグインを採用せず、中央の Cc Bot に集約すると決めた。Discord の規約上はこれで問題ない (Bot API であり、セルフボットではない)。ただし、公式プラグインが他者の入力に対して持っている安全策は、中央 Bot でも同じものを持つ。

### 4.1 他者の入力

- **本人を識別する**: Discord ユーザー ID と Cc の本人 (principal) を、本人の Worker の端末認証で結び付ける。名簿の役職は Access Permission にだけ使い、AI 実行の認可には使わない。名簿に無い人は本人として扱わない。
- **保留を既定にする**: セッションのスレッドに他者が書いた発言は、今は「「表示名」さんからの指示: 本文」として稼働中の AI へ直接注入される (`src/discord/ingress.ts`)。これを、`ConversationIngressPort` の `held` に変え、本人の Worker へ「保留中の入力」として通知する。本人が採ったものだけが、本人の指令としてセッションに入る。
- **許可リストは本人が持つ**: 本人が「この人の入力は確認なしで入れてよい」と決めた相手だけ、保留を飛ばして入れる。許可リストは本人の Worker が持ち、中央の管理者は書き換えられない。公式プラグインの文書の警告どおり、許可した相手はツールの承認まで本人の権限を代行し得るので、承認の中継は許可リストと分ける (4.3)。
- **本文はデータとして渡す**: 採った入力も、他者の文章はデータの枠に入れて渡す (GitHub Issue の本文で既にやっている形)。
- **起動も同じ**: Session フォーラムへの投稿と `/spawn` は、投稿者が本人でなければ「本人の Worker への起動の依頼」として通知だけにする。

### 4.2 本人の会話の共有

- 共有の単位は本人が決める (セッションごとに、返信だけ / 作業の経過の要約 / すべて)。既定は返信だけにする。
- 共有する前に Worker 側で伏せ字を掛ける (`src/shared/redact-secrets.ts` を出口に掛ける。今の `src/discord/egress.ts` は使っていない)。Cc に秘密を送らない。
- 公式のセッション共有リンクは読み取り専用で、鍵や読んだファイルの中身まで見える。自動では使わない。

### 4.3 承認と回答

- ツールの許可、AI の質問への回答、プランの承認、マージの認可は、本人だけができる。Discord のボタンで答えるときは、押した人が本人であることを Cc が確かめ、さらに Worker が認可 ID・期限・対象のハッシュを確かめる (第 6 章)。
- 今の許可カードの中継 (`src/discord/permission.ts`) は押した人を確かめていないので、この形に直すまで有効にしない。

### 4.4 Discord の API データ

- 中央の Bot がすべての発言を読む形になるので、Developer Policy の目的の限定 (表明した機能に必要な範囲に限る)、profiling の禁止、メッセージ本文を AI の学習に使わないこと、13 歳未満に向けないことが中央に掛かる。
- 公開コードから技術レベルを推定して依頼者メモに持つ機能 (`6596230`) と、発言した人を名簿に自動登録する動きは、profiling と目的の限定に照らして止める。
- 他者の発言が本人の AI 事業者へ送られることを、サーバーのルールで告知する。AI が返信するときは、AI であることを表示する。

## 5. Actio の自動取得・スタンピード

| ケース | 設計上の扱い |
|---|---|
| 本人の GitHub タスクを取得し `claude -p` で処理 | 公式機能・本人契約の許可条件が満たされる場合に許可 |
| 本人が共通の未割当 Issue を引き取る | 本人自身の作業として条件付き許可 |
| 本人がスタンピードで並列・連続実行 | 事前設定した範囲・期限・同時数で条件付き許可 |
| 他人が割り当てた Issue | 通知のみを既定とし、本人が独立して取得・実行を選択 |
| Cc が個人契約残量で自動配分・交代 | 禁止（共有計算資源化・上限回避の防止） |
| 組織イベントから自動で全社業務を実行 | 許可された法人実行ドメインのみ |

(v0.1)

Personal / Volunteer / Corporate の 3 モードを設ける。Personal と Volunteer は本人が設定・開始・停止できる。Volunteer は本人が共通タスクを取得して自分の作業として遂行する。単なる形式的承認や通信の Pull 化で第三者代理利用が許されるわけではない。(v0.1)

**【追加】 個人契約での無人実行の上限**

- スタンピードの既定の同時数と 1 日の件数は、本人の通常の作業量に収まる値にする。今の「5 枠・全プロジェクトを新しい順に消化」(`9ee4a27`) は既定にしない。
- 期限の既定は短くする (例: その日のうち)。期限が切れたら、新しいタスクを取らずに止まる。
- 本人の端末がスリープ・離席中に、他人のイベントで個人 Worker が起きることはない。起きるのは本人が設定した Personal / Volunteer の範囲だけ。

### 実行フロー

1. 本人が対象リポジトリ、タスク条件、期限、並列数、実行方式を設定する。
2. Cc-Worker が Actio から候補を取得し、タスクを排他的に claim する。
3. Worker が本人の認可・Provider Policy・契約種別を再検証する。
4. 許可された公式 CLI 等を起動し、成果物を GitHub へ報告する。
5. 次のタスクを取得する。上限・認可失効・不明な実行状態では停止する。

(v0.1)

### 5.1 【追加】 今の機能の振り分け

今の Cc で、本人の判断を経ずに AI を動かす機能を、3 モードに振り分ける。

| 今の機能 | 振り分け |
|---|---|
| セッションのスレッドへの他者の発言の注入 | 第 4 章の保留にする |
| Session フォーラムへの投稿・`/spawn` による起動 | 本人の投稿だけ Personal。他者の投稿は本人への依頼の通知 |
| AI の質問カードへの回答 | 本人だけ (4.3) |
| 子会社の受付・desk・依頼窓口からの自動起動 | Corporate へ移す。個人 Worker には通知だけ |
| チーム相談の自動返信・技術相談 | Corporate へ移す (API キー)。専用ログイン 1 つで複数人に答える形は廃止 |
| バグ報告の仕分けから修正の委託まで | 仕分けは Cc の決定的処理。修正は Corporate か、本人が引き取った Volunteer |
| Genius の自動回答・Goal & Go の自動継続・停滞時の注入 | 本人が Personal の設定で許した範囲だけ。既定 OFF |
| セッション終了時の Revisor への自動提出 | 本人の設定で許した範囲だけ |
| 点検済みタスクの承認待ちなしの委託 (`0738d2e`)、質問で止まらない着手 (`651a716`) | 本人の Personal / Volunteer の設定の内側でだけ |
| Discord からの PowerShell 実行 (`2c95316`) | 本人のマシンに対する本人の指令だけ |
| リアクションワークフロー | 押した人が本人のときだけ。権限を外すヘッドレス実行は廃止 |
| 月次予算・会社ごとのセッション上限・個人の AI 予算 | 個人契約の配分としては廃止。Corporate の API キーの予算としてだけ残す |
| 連合 (拠点ロール) | Cc-Worker の土台に作り替える (第 1 章) |

## 6. 指令管制・認可・障害対応

```typescript
interface Command {
  id: string;
  dedupeKey: string;
  issuerId: string;         // 実際の発行者
  principalId: string;      // 実行主体
  endpointId: string;
  action: string;           // 登録済み Capability
  payload: unknown;
  authorizationId?: string; // 【変更】 AI 実行を伴う Capability では必須 (下記)
  expiresAt: number;
}
interface ExecutionEndpoint {
  id: string;
  ownerId: string;
  domain: "personal" | "corporate";
  transport: "cc-worker" | "http" | "webhook" | "local";
  capabilities: string[];
}
```

(v0.1。【変更】のコメントだけ v0.2)

認可は Access Permission（Cc の操作）、Execution Permission（対象 Worker への指令）、AI Execution Authorization（個人の AI 利用）に分離する。既存 Cc の許可を再利用するが、管理者権限による個人 AI 認可の代替を認めない。(v0.1)

Capability 例: `worker.status` / `session.spawn` / `session.stop` / `task.execute` / `stampede.start` / `stampede.stop` / `artifact.collect`。API は登録済みアクション・宛先・入力スキーマに限定し、任意 URL・任意シェル実行を公開しない。(v0.1)

通信は端末認証付き TLS を基本とし、個人 Worker による Pull を推奨する。Cc の既存の指令・委託経路と重複させない。認可は対象・ハッシュ・期限・失効状態を Worker 側でも確認する。実行主体、指令 ID、認可、結果を監査し、AI 認証情報や不要な機密を中央に送信しない。(v0.1)

既存の `dedupe_key` と実行 lease を利用する方針。再配信時には保存済み結果を返し、外部副作用の成否が不明なら照合まで再実行しない。利用上限時は停止し、他人の契約への切替はしない。(v0.1)

**【追加】 認可の規則**

- **個人ドメインでは `principalId` = Endpoint の `ownerId`**: 個人 Worker が受け付けるのは、実行主体が持ち主本人の指令だけ。`issuerId` が他人の指令は、AI 実行を伴わない Capability (`worker.status` など) か、本人への通知にしかならない。
- **AI 実行を伴う Capability は `authorizationId` 必須**: `session.spawn` / `task.execute` / `stampede.start` など。認可は本人の Worker が発行し、Worker が検証する。Cc は認可を発行できない。
- **AI セッション自身は認可を出せない**: 今の Cc は、ローカル HTTP API (inject・許可の応答・質問への回答・プランの承認・起動) に認証が無く、AI セッション自身も呼べる。設定の更新も MCP ツールとして AI に渡っている (`src/mcp/settings-tools.ts`)。Worker の認可・Provider Policy・許可リスト・共有範囲の変更は、AI セッションからは呼べない面 (本人の対話操作と端末認証) に限る。
- **設定と名簿の更新に行為者の確認を入れる**: `PUT /v1/admin/settings` と社員名簿の API には今、行為者の確認が無い (コメントにある `adminAuth` middleware は実体が無い)。Access Permission の対象にする。
- **本人の端末からの入力も本人の指令として数える**: 今は端末や WebUI で本人が打った入力が「指示者」に数えられず、他者が 1 回発言するとその人が「直近の指示者」になる。指示者は自己申告の `source` 文字列ではなく、認証された `issuerId` から決める。
- **失効**: 本人がいつでも全認可を一括で失効できる。失効したら新規の取得と起動が止まる。

## 7. 【追加】 他者のデータ

- 中央が持つのは、指令・認可・監査に要る最小限 (ID、指令、結果の参照) に限る。他者の発言の本文は、保留中の入力として本人が採るか捨てるまでの期間だけ持ち、期限で消す。
- Discord で発言が消されたら追随して消す (今は `MessageDelete` を扱っていない)。人単位で消す・書き出す手段を持つ。
- 単発呼び出しの記録 (プロンプトを含む) は、Corporate の監査に要る範囲で保持期限を決める。
- README の「個人データ非保管」、AIFormat の個人データ規則と実装を揃える。

## 8. 実装計画・受入条件・未確認事項

| 段階 | 作業 |
|---|---|
| 0 | **【追加】 変更の向きを揃える**: 5.1 の表で個人契約に流れる既定 ON の経路を OFF にし、同じ向きの新機能の追加を止める。公開リポジトリの識別子を外す |
| 1 | 既存 Cc の許可・指令ブリッジ・委託・Worker 登録の確認。重複機能を整理。**【追加】 連合の拠点と同ホストのワーカーの lease を Cc-Worker の土台として評価する** |
| 2 | 実行主体・ドメイン・Capability・Endpoint Registry の拡張 |
| 3 | 個人 Cc-Worker の認可、Pull、claim、停止、監査を実装。**【追加】 会話の保留と本人の採用、共有範囲と伏せ字** |
| 4 | Lictor の公式 Transport 接続とスタンピードの本人設定を追加 |
| 5 | 各社のプラン別 Provider Policy、越境防止、失効・再送・障害試験 |

(v0.1。【追加】だけ v0.2)

**受入条件** (v0.1)

- 他人の個人 Worker を AI 実行目的で起動できない。
- 本人の認可が失効したら新規処理が止まる。
- 未許可の Provider / プランは起動しない。
- 重複指令は副作用を重複させない。
- 個人契約上限に達しても別個人へ自動移譲されない。
- 法人処理が個人契約へ流入しない。

**【追加】 受入条件**

- 他者の Discord の発言・投稿・ボタン・リアクションで、本人の AI セッションに入力が入る・起動する・承認が通ることはない (本人の許可リストに入れた相手の入力を除く。その場合も承認は通らない)。
- AI セッション自身が、AI 実行認可・Provider Policy・許可リスト・共有範囲・設定・名簿を変えられない。
- 中央の Cc が、どの AI 事業者の個人契約でも推論を呼ばない。
- 共有した出力に、伏せ字の対象になる秘密が含まれない。
- Discord で消された発言が、期限内に中央から消える。

**未確認事項** (v0.1): 本資料は会話で合意した方向と設計提案を整理したもので、現行コードへの実装・差分検証は未実施。具体的な組織内の個人契約運用、無人スタンピード、各プランの第三者組み込み条件について事業者の個別許諾は未取得。規約適合の保証ではない。Endpoint Registry、Pull 方式、型定義は提案であり、現行 API の確定仕様ではない。

**【追加】 未確認事項**: OpenAI・xAI・Google の行と参照先は、このレビューで一次情報を確かめていない。運用ホストの実際の設定値 (どの機能が ON か) は見ていない。

### 参照先 (v0.1 の前段の調査資料)

- OpenAI: https://openai.com/policies/terms-of-use/ ・ https://openai.com/policies/sign-in-with-chatgpt-terms/ ・ https://openai.com/policies/services-agreement/
- Anthropic: https://www.anthropic.com/legal/consumer-terms ・ https://www.anthropic.com/legal/commercial-terms ・ https://code.claude.com/docs/en/legal-and-compliance ・ https://code.claude.com/docs/en/headless
- xAI: https://x.ai/legal/terms-of-service ・ https://docs.grok.com/ ・ https://spacexsi.com/legal/terms-of-service-enterprise
- Google: https://policies.google.com/terms ・ https://ai.google.dev/gemini-api/terms ・ https://antigravity.google/docs/faq
- 既存プロジェクト: https://github.com/LUDIARS/Concordia ・ https://github.com/LUDIARS/Lictor

---

# 第 2 部 v0.1 へのレビュー

## 総評

v0.1 は、現在地レビューで最も重い指摘 (他者の入力が運用者の AI 契約で AI を動かす) に正面から答えている。「共有するのはタスクであり、個人の AI 契約枠ではない」「個人契約を中央管理・共有・転用しない」「Cc が個人契約残量で自動配分・交代しない」「管理者権限による個人 AI 認可の代替を認めない」は、Anthropic の文言 (アカウントを他人が使える状態にしない、consumer subscription 経由でリクエストを流さない、利用者に代わって個人プランの認証情報で流さない) とよく合う。Provider Policy の Fail Closed、Pull、Worker 側での再検証、受入条件の書き方も筋がよい。

足りないのは、次の 3 点。

1. **会話の扱い**: v0.1 はタスクと指令を設計したが、今の Cc で最も多く本人の判断を飛ばしている経路は会話 (スレッドへの発言の注入、カードへの回答、フォーラム投稿による起動) で、ここが書かれていない。指示の目的「自分の AI との会話を共有しつつ動かす」の「共有」の側も無い。
2. **「本人」の作り方**: v0.1 は `principalId` と AI Execution Authorization を置いたが、今の Cc には持ち主の概念が無く、ローカル API は無認証で、AI セッション自身が設定や承認を変えられる。この土台の穴を塞がないと、型を足しても認可が迂回される。
3. **中央が AI を呼ぶか**: 中央の Cc 自身 (要約、仕分け、相談の返信など) がどの契約で AI を呼ぶかが書かれていない。

## 指摘

| # | 重さ | 指摘 | v0.2 での扱い |
|---|---|---|---|
| R1 | 高 | 会話 (他者の発言・カード・フォーラム投稿) が本人の AI を直接動かす経路が、指令の設計の外に残っている。今の既定の構成で最も多い経路 | 第 4 章を追加。保留を既定、本人の許可リスト、承認は本人だけ |
| R2 | 高 | 「Cc-Worker を拡張」とあるが、今の Cc に Cc-Worker という単位は無い。近いのは連合の拠点で、単位が拠点、本社に従う作り | 第 1 章に出発点を追記。段階 1 の評価対象にした |
| R3 | 高 | 本人の識別と認可の土台が無い: sessions に持ち主の列が無い、ローカル API が無認証、指示者が自己申告の `source` から決まる、設定と名簿の更新に行為者の確認が無い、設定の更新が AI に MCP ツールとして渡っている | 第 6 章に認可の規則を追加。受入条件にも追加 |
| R4 | 高 | 中央の Cc 自身の AI 呼び出しの契約が未定義。今は相談の自動返信・仕分け・要約がホストのログインで動いている | 第 1 章で「中央は AI を呼ばない、要るときは Corporate へ」と決めた。neco の確認が要る (下記 D3) |
| R5 | 中 | `authorizationId` が任意になっている。AI 実行を伴う指令で省けると、認可の分離が形だけになる | 必須にした (第 6 章) |
| R6 | 中 | スタンピードの「条件付き許可」に上限の目安が無い。利用上限は「通常の個人利用」が前提で、5 枠・全プロジェクトの既定はこの前提から外れやすい。個人契約での無人実行は、規約上の「明示的に許す場合」に当たるかが文言で確定しない | 既定値と期限の考え方を追記 (第 5 章)。事業者への確認は D4 |
| R7 | 中 | 起動時の権限 (権限を外す引数、環境変数の受け渡し、自由記述の起動フォーム) が書かれていない | 第 2 章に追記 |
| R8 | 中 | 中央 Bot に集約すると、Discord の API データの規律 (目的の限定、profiling の禁止、学習への利用禁止、13 歳未満) が中央に集まる。技術レベルの推定と名簿の自動登録が当たりやすい | 第 4.4 章と第 7 章を追加 |
| R9 | 中 | OpenAI・xAI・Google の行の方式名 (SIWC、Grok Build、Antigravity CLI など) と参照先は、このレビューで確かめていない。Gemini CLI の文書は「認証方法ごとに適用される規約が変わる」と説明しており、行の書き方 (Antigravity) と合っているかも未確認 | 未確認と明記した。Provider Policy を書く前に一次情報を取る |
| R10 | 中 | 認証情報を読む既存の処理 (`src/auth/anthropic-oauth-usage.ts`) が、v0.1 の「認証情報の抽出・再利用をしない」に反する | 廃止を第 2 章に追記 |
| R11 | 低 | 公式プラグインを採用しない決定は規約上問題ないが、公式が持つ安全策 (送信者単位の許可リスト、メンション条件、承認の中継の警告) を中央 Bot でも持つ必要がある | 第 4 章に取り込んだ |
| R12 | 低 | 段階 1 の前に「既定 ON の経路を止める」段が無い。設計を進めるあいだも同じ向きの機能が入り続ける | 段階 0 を追加 |

## neco に決めてもらうこと

- **D1 許可リストの扱い**: 本人が許可した相手の入力を、保留なしで入れてよいか。入れてよいなら、承認の中継と分けるだけで足りるか。
- **D2 共有の既定**: 本人の会話の共有の既定を「返信だけ」にしてよいか。
- **D3 中央の AI**: 中央の Cc は AI を呼ばない (要るときは Corporate の Worker) でよいか。Corporate の Anthropic 接続を Console の API キーにしてよいか。
- **D4 事業者への確認**: 組織内の個人契約での無人スタンピードについて、事業者に個別に確認するか (Claude Code の法務ページは、認証方法の使い方の相談を営業窓口へ案内している)。確認するまでの既定をどこに置くか。
- **D5 段階 0 の範囲**: 5.1 の表のうち、どれを今すぐ OFF にするか。
- **D6 公開範囲**: この文書と現在地レビューを public リポジトリに置き続けるか。

---

# 第 3 部 決定と作り替えの設計 (v0.3)

## 決定 (neco 2026-12-05)

| # | 決定 | 反映先 |
|---|---|---|
| D1 | 本人が許可した相手の入力は、保留なしで入れてよい | 第 4.1 章のとおり。承認は本人だけ (4.3) |
| D2 | 共有の既定は、他の選択肢を出して決める | 下の「共有の既定の選択肢」 |
| D3 | 中央の AI には API のルートを用意する | 下の「API ルート」 |
| D4 | 個人契約での無人スタンピードは Actio の制限で対応する | 下の「Actio の制限」 |
| D5 | 既定 ON の経路は止めるだけでなく、すぐ作り替える。実装は MELPOT で行う | 下の「作り替えの設計」 |
| D6 | この文書と現在地レビューは、作り替えが終わったら消す。規約に由来する原則は残す | 原則を `spec/architecture/owner-authority-principles.md` に分けた |

## 共有の既定の選択肢 (D2)

| 案 | 中身 | 良い点 | 気になる点 |
|---|---|---|---|
| A 返信だけ | AI が Discord に返す返信だけが共有になる (v0.2 の既定) | 秘密が出にくい。公式 Discord プラグインと同じ | 作業の経過が見えず、「会話を共有しつつ動かす」には薄い |
| B 区切りごとの要約 | ターンの終わりやタスクの区切りで、Worker が経過の要約を投稿する | 他の人が状況を追える。量が少ない | 要約を作る処理が要る (本人の AI で作るか、決定的に組むか) |
| C すべてを伏せ字付きで中継 | 発言・ツール呼び出し・結果を、伏せ字を掛けて中継する | 協働の透明性が最も高い | 伏せ字の漏れの影響が最も大きい。Discord の API データ量も増える |
| D 既定は共有なし、本人が都度出す | 本人が `/share` などで、出す範囲を選んで投稿する | 本人の判断が最も明確 | 手間がかかり、共有が途切れやすい |
| E 場所で分ける | チームのスレッドには B、本人だけの場所には C | 見せる相手ごとに量を変えられる | 設定と場所の管理が増える |
| F セッションごとに本人が選ぶ | 起動時に A〜D を選び、既定は A か B | 仕事の種類に合わせられる | 選ばずに始めたときの既定は別途決める必要がある |

どの案でも、共有の出口で伏せ字を掛け、Cc に秘密を送らない。推奨は F で、既定を B にする形 (区切りごとの要約は量が少なく、共有の目的に合う)。要約は Worker 側で決定的に組む (誰が何をしたか・変更したファイル・テスト結果・次の一手) のを先に試し、AI で作るなら本人の AI で本人の会話として作る。

## API ルート (D3)

中央の Cc が AI を要するときの経路を、個人の契約と分けて用意する。

- **何に使うか**: 今ホストのログインで動いている中央の AI 処理 (チーム相談の自動返信、技術相談、バグ報告の仕分け、ナレッジ検索、要約、Genius の判断など) のうち、残すもの。
- **契約**: Console の API キー (Commercial Terms)。キーは Excubitor の Vault に置き、Cc はプロセスの env で受け取る。Cc の DB や設定 API には置かない。
- **形**: Provider Adapter に `anthropic-api` を足し、Corporate ドメインの Endpoint として登録する。中央の処理は Command として Corporate Endpoint に出す (第 6 章)。個人 Worker には流れない。
- **既定**: キーが無ければ中央の AI 処理は止まる (fail-closed)。ホストのログイン (`claude -p`) にも、誰かのサブスクリプションにも切り替えない。
- **予算**: 月次予算・会社ごとの上限は、この API キーの予算として持つ (個人契約の配分としては廃止)。
- **表示**: 他者と直接やり取りする返信は、AI であることを表示する。
- **他社**: OpenAI・Google・xAI の API を使うときも同じ形にする。規約の一次情報で確かめるまでは登録しない。

## Actio の制限 (D4)

個人契約での自動取得とスタンピードの上限は、タスクを渡す側の Actio で強制する。Cc-Worker の設定だけに頼らない。

- **人ごとの上限**: Actio が、本人ごとに同時 claim 数、1 日の claim 数、claim の有効期限を持つ。上限を超える claim は Actio が拒否する。
- **範囲**: 本人が許したプロジェクトとタスク条件の内側でだけ claim できる。他人が割り当てたタスクは claim の候補に出さず、通知だけにする。
- **期限**: スタンピードは期限付きで始め、期限が切れたら Actio が新しい claim を拒否する。既定の期限はその日のうちにする。
- **既定値**: 同時数・件数の既定は本人の通常の作業量に収まる値にする。今の「5 枠・全プロジェクトを新しい順に消化」は既定にしない。
- **記録**: 誰の契約で、どのタスクを、いつ処理したかを Actio に残す。Cc は残量を見て配分しない。
- **Corporate**: 組織起点のタスクは Corporate の claim として別に数え、個人の claim 枠に入れない。

## 作り替えの設計 (D5、実装は MELPOT)

実装に入りかけたときに当たった、今のコードの変更点。MELPOT での実装の入口として残す。行番号は `655f5bd` 時点。

### 持ち主の識別

- env だけで持ち主を決める: `CONCORDIA_OWNER_DISCORD_IDS` / `CONCORDIA_OWNER_SLACK_IDS`、許可した相手 (D1) は `CONCORDIA_TRUSTED_INPUT_DISCORD_IDS` / `CONCORDIA_TRUSTED_INPUT_SLACK_IDS`。設定画面・API・AI セッションからは変えない (既存の `CONCORDIA_POWERSHELL_OPERATOR_IDS` と同じ扱い)。
- 未設定なら誰も持ち主にならない (fail-closed)。**配備の前に env を入れないと、持ち主自身も操作できなくなる。** 段取りに入れる。
- 判定は純関数に置く (例: `src/staff/owner-principal.ts` に `parseOwnerPrincipal` と `inputAuthority(platform, userId) → owner | trusted | other`)。env を読むのは adapter に分ける。

### 操作の権限 (1 か所で効く)

- `src/staff/capability-authorization.ts` の `authorizeStaffCapability` が、Discord・Slack・HTTP API の役職判定の共通の入口になっている (呼び出しは `src/bootstrap/core.ts`、`src/chat-worker.ts`、`src/api/prs.ts`、`src/pr/local-pr-merge.ts`、`src/powershell/runtime.ts`)。
- ここで `converse` 以外の capability (`session_spawn`・`session_control`・`session_end`・`merge_pr`・`kill_switch`・`host_shell`・`reaction_workflow`・`knowledge_intake`) を持ち主に限る。持ち主は役職によらず自分の Cc のすべての操作を行える。
- これで次がまとめて持ち主だけになる: フォーラム投稿と `/spawn` による起動 (`src/discord/forum-spawn.ts:252` の `isLaunchUserAllowed`)、プランの判断・運用操作 (`isSessionControlUserAllowed`)、マージ、キルスイッチ、PowerShell、リアクションワークフローの発火。
- 起動を断るときの返事は「持ち主に依頼として伝えた」に変え、持ち主の Worker へ依頼の通知を出す (今は「起動権限がありません」で終わる)。

### 会話の保留と採用

- `src/discord/ingress.ts` で、セッションのチャンネルに合致して active を確かめた直後、`handlePlanReply` の前に発言者を判定する。`IngressDeps` に `inputAuthority` を足し、未注入は other として扱う。
- other の発言は AI に渡さず、「保留した。持ち主が採用と返信すると渡る」と返す。
- 持ち主が保留中の発言に返信で「採用」と書いたら、返信先の本文を、発言者を明記したデータの枠に入れて持ち主の指示として渡す。
- trusted の発言は今の経路 (`ConversationIngressPort` と inject) で渡す。
- Slack (`src/slack/bot.ts`)、子会社の Bot、連合の転送にも同じ判定を入れる。

### 承認と回答

- AI の質問カード: `src/discord/bot.ts` の `authorizePendingQuestion` は、通常のセッションの質問に誰でも答えられる (自動ループとトリアージの質問だけを判定している)。通常のセッションも持ち主だけにする。
- ツールの許可カード: `src/discord/permission.ts` の `dispatchPermissionInteraction` に、押した人が持ち主かの判定を足す。足すまで `discord.permission_requests_enabled` は OFF のまま。
- 承認の結果は、押した人ではなく認可 ID (第 6 章) で Worker が確かめる形へ移す。

### 権限を外す実行と認証情報

- `src/platform/reaction-workflow.ts:1281` の `dangerouslySkipPermissions: true` を外す。ツールの許可は持ち主の Claude Code の設定に従わせる。
- Codex の `danger-full-access` と `--ask-for-approval never` は、本人が Worker の設定で許したときだけにする (catalog の既定から外す)。
- `src/auth/anthropic-oauth-usage.ts` (認証情報のファイルを読んで内部 API を呼ぶ) を廃止する。
- `src/mcp/settings-tools.ts` の `concordia_update_settings` を AI セッションに渡さない。`PUT /v1/admin/settings` と社員名簿の API に行為者の確認を入れる。

### 既定 ON の自動処理

第 1 部 5.1 の表のとおり、個人契約に流れるものは本人の Personal / Volunteer の設定の内側へ、組織起点のものは API ルート (D3) へ移す。移すまでは止める。

### 検証

- 持ち主・許可した相手・その他の 3 者で、起動・会話・質問の回答・許可カード・リアクション・マージがそれぞれ期待どおり通る / 止まることをテストで確かめる。
- 持ち主の env が未設定のとき、すべての操作が止まることを確かめる。
- 今の `src/discord/ingress.test.ts` などのフィクスチャは、発言者を持ち主として配線し直す必要がある。

