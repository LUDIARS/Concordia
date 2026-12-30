# 個人契約での起動の起点と本人の証拠 (T9a、2026-12-19 改訂)

**Requirement ID: `SPEC-CC-PERSONAL-CONTRACT-AUTO-STOP`**

- 正本: [分散実行の設計 v0.4](../plan/2026-12-05-distributed-execution-design.md) 第 1 部 §5・§5.1・§6、第 3 部「既定 ON の自動処理」
- 2026-12-19 の改訂の正本: [無人起動の定義と本人の券](../plan/2026-12-19-unattended-launch-and-owner-ticket.md) (「定義」「本人の証拠」「本人の券」)。実装の作業指示は [tasks/2026-12-19-unattended-launch-neon.md](../plan/tasks/2026-12-19-unattended-launch-neon.md) (段 1〜9)
- 原則: [持ち主の権限で動く](../architecture/owner-authority-principles.md)
- 関係: [ワンショットの別アカウント固定](separate-account-one-shot.md) (T3)、[持ち主の識別](../setup/owner-principal.md) (T4)、管理トークン (T5)、[管制カード](control-cards.md) (実装カード・朝の確認)、[指令ブリッジ](agent-instructions-bridge.md) (出し手の依頼)、[本人のウィジェット向けブリッジ](cost-observability.md#SPEC-COST-WIDGET-BRIDGE) (ウィジェットの入口)、[連合](federation-link.md#SPEC-FED-SITE-PROPOSAL-TARGET) (拠点を実行先にする)

## 目的

個人契約 (その PC の Claude / Codex の CLI ログイン) で、**本人の証拠が無い** AI の起動・入力が起きないようにする。

2026-12-05 (T9a) は「持ち主本人の直接の操作 (`self`) 以外は起動しない」として、無人の起動を一律に断った。2026-12-19 に持ち主 (neco) が線を引き直した (原文「まず自動化を公式がやる時点で無人軌道についての認識を改めろ」「無人起動の定義決めようぜ」「あと他人のなりすましをぶろっくしたい」「ticketだけで」)。

- **無人であることだけを理由に起動を断らない。** 無人の依頼は「起動の提案」(`launch_proposals`) として貯め、持ち主が実装カードで実行したものだけを動かす。
- **「本人」は証拠で決める。** 要求の本文の名乗りでは決めない。証拠が無ければ無人として扱う。
- 起点を `self` にする新しい経路は **本人の券** (`owner_tickets`) だけ。券は本人の証拠がある指示・承認の処理の中でだけ作る。
- 他人起点 (`other`) の関所は変えない。
- 2026-12-29 K.M. 決定「承認はワークフローの依頼を止めずCcから渡されたキーがあれば自動実行ね」「個人契約でよい」: **人が名前で登録した本人のワークフロー**は、依頼ごとの承認なしに個人契約のクラウドのセッションで動かしてよい。登録した範囲と回数の上限の中で、Cc が 1 回限りの鍵を出したときだけ。C++ 版の [`session-runs`](session-runs.md) だけに効き、TS 版の判定と下の区分は変えない。
- 提案に回すと決めたのはカイゼンと出し手の依頼の 2 つ。それ以外の無人の仕事 (下の「新しい定義での区分」の B・C の残り) は、持ち主が決めるまで T9a のまま止める (設計書の未決 1・2)。止めた処理は別アカウント (組織名義の API キー) で動かす予定で、その経路は T9b で作る。それまでは既定 OFF・起動前に拒否し、個人ログインへは落とさない。

## 定義 (2026-12-19)

**無人起動 = 起動の鎖をさかのぼっても、その仕事を頼んだ人間の指示に行き着かない起動。**

「その場に人がいるか」では決めない。引き金が時計でも、間にエージェントが何段入っても、頼んだ人間の指示に行き着くなら有人。起動は 3 つの軸で見る。

| 軸 | 問い | 値 |
|---|---|---|
| 1 | その仕事を頼んだ人間がいるか | 有人 / 無人 |
| 2 | その人間は持ち主本人か | 本人 / 他人 |
| 3 | 軸 2 を何で確かめたか | 証拠あり / 名乗りだけ |

**名乗りだけの要求は「本人」にしない。** 証拠が無ければ無人として扱う。起点の 3 値の型 (下の「起点」) は T9a のまま使い、`self` = 有人・本人で証拠あり、`self-automation` = 無人 (名乗りだけを含む)、`other` = 他人、と読む。

### 鎖

- 起動の起点 (`launch_origin`) は Concordia だけが書く。セッション側からは書けない (`src/api/sessions/shared.ts` の `WritableMetadataSchema`。券の ID `owner_ticket_id`・提案の ID `launch_proposal_id`・入口 `owner_entry`・段 6 の `session_secret_hash` / `owner_stamp_verified` も同じ保護キー)。
- 有人・本人のセッションが委託で起こした子は、有人・本人を引き継ぐ (2026-12-10 の決定を保つ。下の「委託の扱い」)。
- 同じ仕事の続き (コンテキスト切れの引継ぎ、質問待ちからの再開) は新しい起動として数えず、元の鎖の値を引き継ぐ (方針。どの行に当てはめるかは下の区分 A。今のコードの扱いは「止めた機能の一覧」のとおり)。
- 既存のセッションへの入力 (止まったセッションへの声かけ、委託の状態の通知、Revisor の結果) は起動ではない。入力先のセッションの鎖は変わらない。

### 判定表

| 起動 | 判定 | 扱い | 実装 |
|---|---|---|---|
| 持ち主が端末・Discord・Slack・WebUI・本人のウィジェットで起動 (証拠あり) | 有人・本人 | すぐ動く | 下の「入口ごとの起点」 |
| 有人・本人のセッションからの委託の子・孫 | 有人・本人 | すぐ動く | `resolveDelegationOrigin` |
| カイゼンの提案 (AI が中身を決める定時の仕事) | 無人 | 起動せず、`kaizen-fix` の提案とカードに積む。持ち主の実行 (承認) で券 `card-approval` ができて動く | `src/scheduler/agent-jobs/kaizen-applier.ts` |
| 出し手の依頼で、本人のリモート MCP を通ってきたもの (証拠あり) | 有人・本人 | 指示と一緒に券 `remote-instruction` ができ、すぐ動く | `src/api/remote-owner-entry.ts` |
| 出し手 (dots・Duet・Muse・Grok・Gemini の Agent) の依頼で、指令ブリッジから来たもの (持ち主に言われて出したものも、自分の判断で出したものも) | 無人 | 起動せず、`agent-request` の提案とカードに積む。承認で券 `card-approval` ができて動く | `src/api/desk-agent-intake.ts` |
| 依頼窓口・GitHub Issue・子会社・連合の拠点 | 有人・他人 | 今の関所のまま | 下の「止めた機能の一覧」 |

朝のカードで持ち主が承認した提案は、その時点で券ができ、有人・本人になる。出し手の依頼は、持ち主に言われて出したかどうかを Concordia から区別できないので、どれも承認を通す。急ぐ指示は Web (WebUI・ウィジェット) か本人のリモート MCP から直接出す。

## 本人の証拠

「本人」と認める証拠は次のものだけ (CC-UL-INV-02)。

| 証拠 | 入口 | 実装 |
|---|---|---|
| 管理トークン (`x-concordia-admin-token`) | WebUI | 定数時間比較 (`src/admin/admin-actor.ts`) |
| リモート呼び出し元トークン (`x-concordia-remote-caller`) | 本人のリモート MCP (窓口は dots。今ある Duet の直接の起動も残す) | `src/shared/remote-caller-token.ts`。効くのはセッションの起動 (`/v1/admin/spawn-session`) と `/v1/remote-owner-entry/*` だけ |
| Tendentia 呼び出し元トークン (`x-concordia-tendentia-caller`) | Tendentia の collector | `src/shared/tendentia-caller-token.ts`。効くのは Tendentia の 8 つの Grok 委託の起動と、その run の開始時刻・終了の口だけ。`self` にはならない |
| Discord・Slack の受け口が検証した行為者 | Discord・Slack | HTTP の本文の行為者 ID は、Bot の adapter だけが持つ内部トークン (`src/shared/internal-actor-token.ts`) を付けた要求からだけ受ける |
| 鎖 (`launch_origin = self` の親) | 委託・クラウド投入・タスクの作成 | `src/personal-contract/delegation-origin.ts`。段 6 で、親として出す要求にセッションごとの秘密 (`x-concordia-session-secret`) を添えさせ、持ち主が端末で開いたセッションには本人の印 (`x-concordia-owner-stamp`) を求める。強制は設定で ON にする (既定 OFF。下の「鎖の根元 (段 6)」) |
| 本人の券 | 実装カードの実行 (Web の指示・承認)、ウィジェットの指示、本人のリモート MCP の指示 | `src/personal-contract/owner-ticket.ts`・`owner-ticket-service.ts`。上の証拠で本人と確かめた指示・承認の処理の中でだけ作る |
| ウィジェット呼び出し元トークン (`x-concordia-widget-caller`) + Tailscale の本人のログイン + 端末の鍵 (`x-concordia-owner-device`) | 本人の iPhone のウィジェット | `src/shared/widget-caller-token.ts`、`src/owner-widget-entry/device-key-*.ts`、`tools/widget-bridge.mjs` |

## 本人の券

本人の指示 1 件につき 1 枚、Concordia が作る使い捨ての記録 (`owner_tickets`、migration 187)。起動が「本人の指示から始まった」ことを券で示す。券は Concordia の中だけで作って使い、外へ渡す値 (トークン・ハッシュ・期限・失効) を持たない。券を作る HTTP の口も無い (読み取りの `GET /v1/owner-tickets` だけ。管理トークン)。指令ブリッジの重複判定キー (`dk_<32 桁 hex>`、CC-INST-INV-11) とは別物。

| 場面 | 本人の証拠 (`evidence`) | 券の種類 (`issued_via`) | 口 |
|---|---|---|---|
| WebUI の `/control` で実装カード (登録したタスク `owner-task`) を実行する | `admin-token` | `web-instruction` | `POST /v1/launch-proposals/:id/run` |
| カードに積まれたカイゼン (`kaizen-fix`)・出し手の依頼 (`agent-request`) を実行 (承認) する | `admin-token` | `card-approval` | `POST /v1/launch-proposals/:id/run` |
| 本人のウィジェットから指示を出す | `widget-caller+owner-device` | `widget-instruction` | `POST /v1/owner-entry/instructions` |
| 本人のリモート MCP を通ってきた出し手の指示 | `remote-caller-token` | `remote-instruction` | `POST /v1/remote-owner-entry/instructions` |

- 種類と証拠の組は `evidenceAllowedForIssuedVia` で固定する。提案の種類からの券の種類は `issuedViaForProposalKind` (`src/launch-proposals/proposal-domain.ts`)。
- 券を作る、提案を承認済みにする、券を使用済みにする、を 1 つのトランザクションで行い、そのあとで起動する。提案・カードのコードは 1 つの口 `ProposalLaunchPort` (`src/launch-proposals/launch-port.ts`) だけを通して券と起動を呼ぶ (実装は `owner-ticket-launch-adapter.ts`)。口の向こうは、Nexus が起動を持ったときに差し替える。
- 起動の経路は、使用済みにしたばかりの券の ID (`ownerTicketId`) を Concordia の中から受け取ったときだけ起点を `self` にする (`resolveLaunchOrigin`)。HTTP の本文・ヘッダーからは読まない。起動したセッションの metadata に `owner_ticket_id`・`launch_proposal_id`・入口 (`owner_entry`: `widget` / `remote-mcp`) を残す。
- 同じ提案・同じ `request_id` でもう一度呼ばれても、券は増えず、起動も増えない。最初の結果を返す。起動に失敗した券は使用済みのまま残し、提案は `launch_failed` にする。やり直しは持ち主がもう一度指示・承認したときに新しい券で行う。
- 券・提案の保存先を読めない・書けないときは `owner_ticket_unavailable` / `launch_proposal_unavailable` (503) で断る。券なしで起動する形に黙って落とさない。
- 拠点を実行先に選んだ提案は、本社では券を作らない。拠点の Concordia が拠点で確かめた証拠で券を作る (段 8、[連合](federation-link.md#SPEC-FED-SITE-PROPOSAL-TARGET))。

## 起点 (`origin`)

| 起点 | 意味 | 個人契約で |
|---|---|---|
| `self` | 有人・本人で証拠あり。持ち主本人の認証済み操作が直接の引き金で 1 操作 1 入力のもの、本人の券を使った起動、有人・本人の鎖を継ぐ委託 | 動かす |
| `self-automation` | 無人。本人が設定したものでも、連鎖 (AI の出力や前の処理の完了が引き金)・定時・再試行・リアクション起点・自動継続・停滞時の注入。証拠の無い名乗りもここ | 止める。ただしカイゼンと出し手の依頼は、起動を断るのではなく提案に積む (起動の経路に乗らない) |
| `other` | 他人・組織のイベント、Cc 自身の推論、連合の拠点からの起動 | 止める |

- 判定は純関数 `src/personal-contract/launch-origin.ts` (`decidePersonalContractRoute` / `personalContractLaunchRefusal`)、`src/personal-contract/launch-actor.ts` (`resolveLaunchOrigin`)、`src/personal-contract/inject-origin.ts` (`injectSourceOrigin` / `personalContractInjectAllowed`)。
- 断るときのエラーは `personal_contract_unattended_launch_refused: origin=<起点>` で始まる。
- 別アカウントの経路が配線済みかは `SEPARATE_ACCOUNT_SESSION_ROUTE_WIRED` (T9a では `false` 固定)。

### HTTP の起動要求の起点 (`resolveLaunchOrigin`)

ルートは自分で `self` を付けない。アダプター (Discord・Slack・WebUI) が行為者を渡し、ルートがその行為者を持ち主の判定 (T4 の `InputAuthorityResolver`) で引き直す。

| 証拠 | 起点 |
|---|---|
| 連合の拠点からの起動 (`launch_via: "federation"`) | `other` (ほかの証拠があっても) |
| 管理トークン (`x-concordia-admin-token`、T5) が一致 = 持ち主の WebUI の操作 | `self` |
| リモート呼び出し元トークン (`x-concordia-remote-caller`) が一致 = 本人のリモート MCP (Duet) の操作。セッションの起動 (`/v1/admin/spawn-session`) でだけ見る | `self` |
| Concordia の中で使用済みにしたばかりの本人の券の ID (`ownerTicketId`、`ot_…`)。`ProposalLaunchPort` の起動だけが渡し、HTTP の本文・ヘッダーからは読まない (`src/api/launch-origin-request.ts`) | `self` |
| 行為者 (`requester_discord_user_id` / `requester_slack_user_id`) が持ち主 | `self` |
| 行為者が持ち主でない (判定器が無いときも) | `other` |
| 行為者もトークンも無い | `self-automation` |

- 判定は部署を解決した直後に行う。断る要求では、依頼者の既定値・事前ヒアリングの記録を書かず、作業場所も作らない。
- 断るとき、行為者も連合の印も無く管理トークンが無い・違うなら、WebUI がトークンを求め直せるよう T5 と同じ `admin_token_required` (401) / `admin_token_mismatch` (403) で返す。行為者を名乗ったが内部トークンが無い・違うなら `internal_actor_token_required` (403)。それ以外は 403。

### 行為者の受け取り (内部トークン)

Cc のローカル HTTP API は AI セッションからも呼べる。行為者 (押した人・回答者の ID) を body の自己申告のまま受けると、AI セッションが持ち主の ID を名乗って起動できてしまう。そこで行為者は **内部トークン** を付けた要求からだけ受ける。

- 内部トークンは Bot の adapter (backend 本体の Discord・Slack Bot と chat-worker) だけが持つ。送る側はヘッダー `x-concordia-internal-token` を付ける (`src/shared/internal-actor-token.ts` の `internalActorHeaders`)。
- **本体だけで動かすなら設定は要らない。** env `CONCORDIA_INTERNAL_ACTOR_TOKEN` が無ければ、本体が起動時に乱数のトークン (`crypto.randomBytes` の 32 バイト) を作り、受け口の照合と、同じプロセスの Bot の adapter が送る要求の両方に使う (`resolveInternalActorToken`)。作った値はどこにも書き出さず、ログにも env にも出さない (Cc が起動する AI セッションは env を受け継ぐため)。起動ごとに値は変わる。起動ログには出所 (`internal actor token ready source=generated` または `source=env`) だけを出す。
- **chat-worker を別のプロセスで動かすときだけ**、env `CONCORDIA_INTERNAL_ACTOR_TOKEN` に本体と chat-worker の両方へ同じ値を与える。各プロセスは起動時に取り出して env から消す (管理トークンと同じ)。
- chat-worker は自分ではトークンを作らない。env の値なしで動いた chat-worker の要求は本体のトークンと一致しないので、行為者は断られる (fail-closed)。このとき chat-worker は起動ログに `CONCORDIA_INTERNAL_ACTOR_TOKEN is not set for chat-worker` の警告を出す。本体と chat-worker の値が違うときも同じく断られる。
- トークンが一致しない要求の行為者は受けない (fail-closed)。Discord・Slack からの起動・再開・引継ぎ・雑務の Continue は断り、回答者は捨てる (回答は受けるが、質問待ちの委託を持ち主の操作として再開しない)。
- 対象: `/v1/admin/spawn-session` (`requester_discord_user_id` / `requester_slack_user_id`)、`/v1/sessions/:id/handover`・`/relictor`、`/v1/chores/:id/continue`、`/v1/sessions/:id/answer-question` (`answerer`)、`/v1/sessions/:id/inject` (`discord:` / `slack:` の出所)。
- 管理トークンと、chat-worker を別に動かすときの内部トークンの値は、AI セッションから読めないワークスペースの外に置く (例: Excubitor の秘密の置き場。catalog やリポジトリの `.env` に平文で書かない)。配備の手順は [config-reference](../setup/config-reference.md) の `CONCORDIA_ADMIN_TOKEN`・`CONCORDIA_INTERNAL_ACTOR_TOKEN`。

## 止める場所 (共通の関所)

| 関所 | 何を止めるか | 場所 |
|---|---|---|
| 委託の起動 | `DelegationService` の `runDefinition` で `refuseLaunch` (本番は `personalContractDelegationGate`) が `origin !== "self"` を断る (例外は個人プロダクト `tendentia-grok` の 8 つの委託名だけ。下の「個人プロダクト」)。run 行を作らず、spawn もしない。prompt を作るだけ (`spawn: false`) は対象外 | `src/delegation/service.ts`、配線は `src/bootstrap/core.ts`・`src/chat-worker.ts`・`src/workflow-worker.ts` |
| セッションの起動 | `SpawnRequest.origin` は必須。`spawnSession` は cwd の検証より前に `self` 以外を断る。型を外れて `origin` が無い要求も断る (fail-closed)。委託の launcher は run の起点を必ず渡す (キューから後で起動する run も同じ判定を通る) | `src/control/spawner.ts`、`src/delegation/launcher.ts` |
| 走っているセッションへの inject | inject の関所 (`eventBus.registerInjectGate`) で、許可リストの出所だけを個人契約のセッションへ渡す。Lictor に接続したセッションには掛けない ([Lictor に接続したセッション](#lictor-に接続したセッション))。関所は HTTP の listen より前に登録する (起動直後の inject も通さない) | `src/bootstrap/core.ts` (`personalContractInjectAllowed`・`sessionExemptFromInjectGate`) |
| HTTP の委託 API | `/v1/delegation/invoke` は body の起点の自己申告を使わない。管理トークン・内部トークン付きの持ち主の操作、または親が持ち主本人のセッション (個人の依頼) なら `self`、それ以外は `self-automation` (下の「委託の扱い」)。段 6 の強制が ON のときは、親のセッションごとの秘密が一致しない要求を `self-automation` にする。Tendentia 呼び出し元トークンが一致した要求は、専用の狭い形で受ける ([tendentia-grok-delegation](tendentia-grok-delegation.md)) | `src/api/delegation.ts`、`src/personal-contract/delegation-origin.ts` (`resolveDelegationOrigin`) |
| 起動の提案 (無人の依頼) | カイゼンと指令ブリッジから来た出し手の依頼は、起動の経路を呼ばずに `launch_proposals` に `pending` で積む。起動するのは、持ち主が実装カードで実行し、券を使用済みにしたあとだけ | `src/scheduler/agent-jobs/kaizen-applier.ts`、`src/api/desk-agent-intake.ts`、`src/launch-proposals/service.ts` |

### 入口ごとの起点

| 入口 | 起点 | 場所 |
|---|---|---|
| `POST /v1/admin/spawn-session` (Session フォーラム・`/spawn`・Slack の起動・`/co-spawn`・WebUI の起動と委託ページ・Test フォーラムの起動ボタン・コントロールパネル・ナレッジ検索の試行) | `resolveLaunchOrigin`。Discord・Slack は押した人の ID を内部トークン付きで、WebUI は管理トークンを付ける | `src/api/register-core.ts`、`src/api/launch-origin-request.ts` |
| 連合の拠点の起動 (`remote-session-wiring`) | `other` (`launch_via: "federation"`)。T7 の照合が入っても、別アカウント化までは個人契約で起動しない | `src/federation/remote-session-wiring.ts` |
| 連合の拠点への本社からの返信・回答 (`ingress`) | 連合の経路から来たという事実で断る (出所の `discord:<ID>` では判定しない)。J7: W3 までは本社から拠点を操作しない | `src/federation/remote-session-site.ts` |
| `POST /v1/admin/spawn-session` を本人のリモート MCP <a id="SPEC-PERSONAL-CONTRACT-REMOTE-CALLER"></a> (Excubitor の spec/feature/remote-mcp-duet.md) から呼ぶ | リモート呼び出し元トークンが一致したときだけ `self` (K.M. さん 2026-12-12: Duet は本人の個人ツールで、リモート MCP は本人の Access ログインと OAuth を確かめてから呼ぶ)。トークンは env `CONCORDIA_REMOTE_CALLER_TOKEN` (32 文字以上、起動時に取り出して env から消す。無ければ受けない)。管理トークンと違い、起動以外の口 (fork・inject・設定) には効かない | `src/shared/remote-caller-token.ts`、`src/api/launch-origin-request.ts` (`acceptRemoteCaller`) |
| `POST /v1/spawn` (トークン付きのローカル起動) | 管理トークンが一致したときだけ `self`。行為者の自己申告は受けない。それ以外は `self-automation` で断る | `src/api/spawn.ts` |
| `POST /v1/launch-proposals/:id/run` (Web の `/control` の実装カードの「実行」。段 2) <a id="SPEC-PERSONAL-CONTRACT-LAUNCH-PROPOSAL-RUN"></a> | 管理トークンが一致したときだけ受ける (無い・違う要求は実行も見送りもできない)。工程 (`stages`、1 つ以上)・司令塔・実行先を保存し、券 (`owner-task` は `web-instruction`、`kaizen-fix` / `agent-request` は `card-approval`) を作って使用済みにしてから起動する。起点は券で `self`。実行先に拠点 (`site:<id>`) を選ぶと本社では券も起動も作らず `site_pending` にする (段 8) | `src/api/launch-proposals.ts`、`src/launch-proposals/service.ts`・`owner-ticket-launch-adapter.ts` |
| `POST /v1/owner-entry/instructions` (本人のウィジェット。段 3) | ウィジェット呼び出し元トークンと端末の鍵の両方が一致したときだけ受ける。提案 (`owner-task`) を作り (タスクの参照があればその提案を使い)、券 `widget-instruction` で起動する。起点は券で `self`、metadata の `owner_entry` は `widget`。起点の判定にウィジェット用の枝は足していない | `src/api/owner-entry.ts`、`src/owner-widget-entry/owner-entry-policy.ts`、`src/shared/widget-caller-token.ts`、`src/owner-widget-entry/device-key-service.ts` |
| `POST /v1/owner-entry/tasks` (本人のウィジェット。段 3) | 起動しない。Actio のタスクを作り、種類が実装なら提案 (`owner-task`) も作る。トークンと端末の鍵が要る | `src/api/owner-entry.ts` |
| `POST /v1/owner-entry/session-inputs` (本人のウィジェット。段 3) | 起動ではない。持ち主本人のセッション (`isOwnerPersonalSession`) にだけ出所 `owner-widget` で入力を渡す。子会社・相談 API・別アカウントのセッションは断る | `src/api/owner-entry.ts`、`src/owner-widget-entry/owner-entry-policy.ts` |
| `POST /v1/remote-owner-entry/instructions` (本人のリモート MCP を通った出し手の指示。段 9) | リモート呼び出し元トークンが一致したときだけ受ける (指令ブリッジの鍵だけの要求は断る)。カードの承認を挟まず、提案を作って券 `remote-instruction` で 1 回だけ起動する。起点は券で `self`、metadata の `owner_entry` は `remote-mcp`。`GET /v1/remote-owner-entry/progress`・`/proposals/:id` は同じ証拠で読むだけ | `src/api/remote-owner-entry.ts`、`src/remote-owner-entry/policy.ts` |
| `POST /v1/instructions/desk-requests` (指令ブリッジから来た出し手の依頼。段 4) | 起動しない。出し手の名前 (`dots` / `duet` / `muse` / `grok` / `gemini`) によらず `agent-request` の提案を `pending` で作り、「受け付けた、持ち主の確認待ち」を返す。本文に券・承認・持ち主の指示を名乗っても変わらない | `src/api/desk-agent-intake.ts`、`src/agent-instructions/instruction-policy.ts` |
| 日次カイゼン・依存関係点検の修正案 (`kaizen-daily` / `deps-sweep-daily`。段 4) | 起動しない。クラウドへの自動投入をやめ、修正案を指示の本文ごと `kaizen-fix` の提案にする | `src/scheduler/agent-jobs/kaizen-applier.ts`・`kaizen-runtime.ts` |
| 本社から届いた提案 (`proposal-offer`、連合の拠点の側。段 8) | 起動しない。拠点の `launch_proposals` に `pending` で積む。拠点の持ち主が拠点の実装カードで実行したときだけ、拠点の券で起動する | `src/federation/site-proposal-wiring.ts`、`src/launch-proposals/site-target-policy.ts` |
| `POST /v1/sessions` (Lictor のセッション登録。段 6) | 起動ではなく登録。Cc の起動の記録を持たない登録 (持ち主が端末で開いたセッション) が本人の印 (`x-concordia-owner-stamp`、env `CONCORDIA_OWNER_STAMP`) を添えて一致したときだけ `launch_origin = self` と `owner_stamp_verified` を残す。どの登録にもセッションごとの秘密を発行し、平文は応答で 1 回だけ返す (保存はハッシュ) | `src/api/sessions/lifecycle.ts`、`src/personal-contract/session-secret.ts`、`src/shared/owner-stamp-token.ts` |
| `POST /v1/sessions/:id/fork` (WebUI) | 管理トークンが一致したときだけ `self`。子の metadata に `launch_origin` を残す (`launch_origin`・`account` はセッションの開始・更新の API から書けない保護キー) | `src/api/sessions/lifecycle.ts` |
| `POST /v1/sessions/:id/handover`・`/relictor` | `resolveLaunchOrigin` (WebUI はトークン、Discord の `/handover`・`/relictor` は押した人)。後継の起動の前に断る | `src/api/sessions/end.ts`、`SessionSuccessionService` |
| 自動の引継ぎ (トークン閾値) | `self-automation`。`SessionSuccessionService.relictor`/`handover` は起点を必須の引数に取る | `src/control/succession/auto-succession-watcher.ts` |
| `ask-resume` (委託の子の質問への回答で再開) | 元の run が `self` で、かつ回答者が持ち主のときだけ `self` で再開する。回答者は `question.answered` の `answerer` (Discord・Slack が付ける) | `src/taskflow/ask-detach.ts` (`askResumeOrigin`) |
| 雑務 (chores) の Continue | 押した人 (WebUI はトークン、Discord は ID) の起点で判定し、起動の前に断る | `src/api/chores.ts`、`src/chores/service.ts` |
| キューの雑務の実行 | 依頼者を確かめられないので `other`。CLI を起動する前に run を失敗にする | `ChoresService.tick` |
| クラウド実行の投入 (`/v1/cloud-work/runs`・定時の kicker) | `self-automation`。投入の前に `cloud_personal_contract_refused` で断る。カイゼンの修正案はこの経路を通らない (上の「日次カイゼン」の行)。段 6 の強制が ON のときは、本文の `session_id` のセッションごとの秘密が一致しない要求を `session_secret_invalid` (403) で断る | `src/cloud-work/runtime-service.ts` (`submit(scope, input, origin)`)、`src/api/cloud-work.ts` |
| 技術相談 (プロジェクトを持たない相談部署の起動) | 個人契約の起動ではない (T9b の API の相談)。下の「技術相談の扱い」 | `src/api/register-core.ts`、`src/consultation/api/*` |

### inject の許可リスト

個人契約のセッションへ渡してよい (`self`) 出所は次だけ。一覧は `SELF_INJECT_SOURCES` に置き、「HTTP から名乗れるもの」(`HTTP_SELF_INJECT_SOURCES`) と「プロセスの中だけ」(`PROCESS_ONLY_SELF_INJECT_SOURCES`) に分けてテスト (`inject-origin.test.ts`) で固定する。足すときはこの表と一緒に直す。

HTTP の受け口 (`/v1/sessions/:id/inject`) は、出所の自己申告を次のように確かめる (`httpInjectSourceRefusal`)。

| 出所 | HTTP から受ける条件 |
|---|---|
| `web-ui` | 管理トークンが一致する |
| `owner-widget` | ウィジェット呼び出し元トークンが一致する (無い・違うと `widget_caller_token_required`、403)。本人の入口 `POST /v1/owner-entry/session-inputs` が付ける |
| `discord:…` / `slack:…` | 内部トークンが一致する (Bot の adapter の要求) |
| Enter キーの出所 | 内部トークンが一致し (Bot の adapter の要求)、本文が Enter キーそのもの (`ENTER_KEY_TEXT`) |
| プロセスの中だけの出所 (`cc-session-work-policy`・`cc-project-rules`・`auto:*`・`delegation-prompt`・`handover-handoff-request*`) | 断る (`process_only_inject_source`)。chat-worker がプロセスの中の inject を本体へ取り次ぐ要求 (内部トークン付き) だけは受ける |

| 出所 | 理由 |
|---|---|
| `discord:<id>:…` / `slack:<id>:…` | 持ち主の発言。ID を持ち主の判定で引き直し、持ち主のものだけ。持ち主でない人の発言は `other` |
| `web-ui` (HTTP) | WebUI からの持ち主の入力。受け口で管理トークンを確かめたものだけが名乗れる |
| `owner-widget` (HTTP) | 本人の iPhone のウィジェットからの入力 (段 3)。ウィジェット呼び出し元トークンを確かめたものだけが名乗れる |
| `discord-enter`・`discord-enter-fallback`・`slack-enter-fallback` (HTTP) | 本文を持たない Enter キー (前の入力の確定)。内部トークン付きの Bot の要求で、本文が Enter キーのときだけ |
| `cc-session-work-policy`・`cc-project-rules` (プロセス内) | 起動に付く作業方針・ルールの配信 |
| `auto:launch-brief`・`delegation-prompt` (プロセス内) | 起動に付く依頼文 (起動そのものが起点の判定を通っている) |
| `auto:session-end` (プロセス内) | セッション終了の指示 |
| `auto:launch-brief-notice`・`auto:relictor-handoff`・`auto:handover-handoff`・`handover-handoff-request`・`handover-handoff-request-enter` (プロセス内) | 持ち主の引継ぎ・再起動の配信。引継ぎは起点の判定を通った操作だけが起こす |

渡さないもの (例): `auto:goal-and-go`・`auto:stall-nudge`・`auto:delegation-watchdog`・言語ガード・管制・お伺い・`delegation:*`・`taskflow:*`・コンパクションの文脈の再注入 (`phase-compaction:*`)・`relay-human:*`・Revisor の通知・`reaction-workflow`・`bug-bounty`・経営・エラー自動修正・テスト交通整備・スキルの配信 (`discord:cc-skill`)・出所の無い inject。

### Lictor に接続したセッション

Lictor に接続したセッションは正規の経路として扱い、inject の関所を掛けない (2026-12-10 持ち主の判断)。

- 対象: `metadata.wrapped_by = "lictor"` のセッション。端末を包む wrap (`lictor claude` など) と、Remote Control で起動したセッションへの後付け (attach。Lictor `spec/feature/bridge-session-attach.md`) の両方。
- 許可リストに無い出所 (Revisor の結果・Goal & Go の自動継続・停滞時の注入・委託の状態の通知など) も、ほかの関所 (継続の関所・質問待ちの保留など) を通れば届く。
- 判定は `sessionExemptFromInjectGate` (`src/personal-contract/session-contract.ts`)。宛先が見つからないときは関所を掛ける (fail-closed)。
- 変えないもの: セッション・委託の起動の関所、許可応答と回答の受け口、Genius の自動回答 (`unattendedInputAllowed`)、連合の拠点の受け口 (`runsOnPersonalContract`)。これらは個人契約かどうか (`sessionRunsOnPersonalContract`) で決めたまま。
- `stalled-session-nudge` などの既定 OFF の機能は既定のまま。関所が外れても、機能を ON にしない限り送られない。

### 許可応答と回答の受け口

`POST /v1/sessions/:id/permission-response` (ツールの許可) と `POST /v1/sessions/:id/answer-question` (質問への回答) は、AI の実行を先へ進める操作なので、行為者を確かめる (`qaActorRefusal`、`src/api/sessions/qa-actor.ts`)。

| 要求 | 扱い |
|---|---|
| 管理トークンが一致する (WebUI) | 持ち主の操作として受ける。WebUI (`web/src/api.ts`) は管理トークンを付け、無い・違うと言われたら入力を求めて送り直す |
| 内部トークンが一致する (Discord・Slack の Bot) | 宛先が個人契約のセッションなら、押した人 (許可応答は `actor`、回答は `answerer`) が持ち主のときだけ受ける。押した人が無ければ `personal_contract_actor_required`、持ち主でなければ `personal_contract_actor_not_owner` (403)。個人契約ではないセッション (consult-api・`account=separate`) は押した人を問わない |
| どちらも無い | 401 `admin_token_required`。トークンが違えば 403 (`admin_token_mismatch` / `internal_actor_token_required`) |

送り手: Discord の許可ボタン (`src/discord/permission.ts`) と回答 (`src/discord/question.ts`)、Slack の回答 (`src/slack/bot.ts`) は内部トークンと押した人を付ける。Discord の Bot が本体に埋め込まれているときの回答は HTTP を通らない (`answerPendingQuestion` を直接呼ぶ)。

## 止めた機能の一覧

再開の条件は、下の表で別に書いたものを除き **別アカウント化** (T9b で別アカウントの対話セッション・委託の起動経路を作り、`SEPARATE_ACCOUNT_SESSION_ROUTE_WIRED` を外して、`separate-account` の振り分けを各起動側に配線すること)。それまでは設定を ON にしても起動しない。

2026-12-19 の改訂 (段 1〜6) で変わった行は、カイゼン (提案に積む)、出し手の依頼 (依頼窓口を通らず提案に積む)、AI セッションからの委託 (段 6 の秘密と本人の印) の 3 つ。ほかの行は T9a のまま。

| 機能 (§5.1 の行) | 起点 | 止め方 | 設定・関数 |
|---|---|---|---|
| 子会社の受付・desk (子会社の窓口) からの自動起動 | other | ガード判定・個人 AI 予算の消費より前に断り、依頼者に「別アカウントへ移すまで止めている」と返す | `processSubsidiaryRequest` (`src/subsidiary/gate.ts`、`SubsidiaryGateDeps.launchRefusal`)。委託は `origin: "other"` |
| 依頼窓口 (本社の desk) からの起動 | other | 既定 OFF。DB に ON が残っていても実効値は OFF で、ON でも起動の前に断る (依頼は `launch_failed` になる)。プロジェクト管制の起動・委託も同じ。指令ブリッジから来た出し手の依頼 (`POST /v1/instructions/desk-requests`) は段 4 からこの経路を通らず、`agent-request` の提案になる (下の行) | `desk.enabled` (既定 `false`、`getDeskEnabled` は実効値)、`createDeskRuntime` の `launch` / 管制の `launch` (`src/desk/runtime.ts`)、`createDeskDelegationPorts.delegate` (`origin: "other"`) |
| 指令ブリッジから来た出し手 (dots・Duet・Muse・Grok・Gemini の Agent) の依頼 (段 4 で変更) | self-automation (無人) | 起動しない。`agent-request` の提案を `pending` で作り、`agent-proposal` の実装カードに出す。持ち主が実行 (承認) したときだけ券 `card-approval` で 1 回起動する | `src/api/desk-agent-intake.ts` (`parseAgentProposalIntake`)、`LaunchProposalsService.createOrFind`。再開の条件ではなく、承認で動く形が正 |
| バグ報告の仕分け・hotfix の委託 | other | 委託の関所で断る。仕分けは失敗として数え、上限に達すると権限者へ回る (通知) | `src/bootstrap/bounty-runtime.ts` (`origin: "other"`)。inject の出所 `bug-bounty` も渡さない |
| GitHub Issue の修正の委託 | other | 委託の関所で断る (Issue は他人が書いた入力) | `startIssueFix` (`src/github/dispatch.ts`、`origin: "other"`)。workflow `github` は元から既定 OFF |
| Genius の自動回答 (ゴールを止める質問への回答) | self-automation | 既定 OFF。DB に ON が残っていても実効値は OFF。個人契約のセッションには判定まで進めない | `session.goal_stop_question_guard_enabled` (既定 `false`、`getGoalStopQuestionGuardEnabled` は実効値)、`startGoalStopQuestionGuard` の `isActiveSession` (`unattendedInputAllowed`) |
| Goal & Go の自動継続 | self-automation | inject の関所で `auto:goal-and-go` を渡さない | 許可リスト。run ごとの `goal_and_go` の既定は変えていない (inject が届かないので継続しない) |
| 停滞時の注入 (停止セッションの nudge・委託の watchdog) | self-automation | 停止 nudge は既定 OFF。どちらも inject の関所で渡さない | `CONCORDIA_STALL_NUDGE_ENABLED` (既定 OFF、`1` で ON)、`auto:stall-nudge` / `auto:delegation-watchdog` / `delegation:*:watchdog` |
| その他の自動 inject (言語ガード・管制・お伺い・taskflow の分解・委託の継続と状態の通知・Revisor の結果・依頼窓口の通知・コンパクションの再注入) | self-automation | inject の関所で渡さない (許可リストに無い) | `SELF_INJECT_SOURCES` |
| リアクションワークフローからの指示 (🤝 の委託を含む) | self-automation | inject の関所で `reaction-workflow` を渡さない (押した人が本人でも)。ヘッドレス実行は元から停止中 | workflow `reaction` は元から既定 OFF |
| オートループ (スタンピード `9ee4a27`・点検済みタスクの承認待ちなしの委託 `0738d2e`・質問で止まらない着手 `651a716`) と共有バックログの自動取得 | self-automation | 巡回を始めない。委託も関所で断る | `createAutoLoopRuntime().start` (`src/bootstrap/auto-loop.ts`)、委託は `origin: "self-automation"` |
| 朝の Actio 取り込み・定時実行 (cron)・dots 失敗時の代行・好奇心の散歩・部分の再委託・ナレッジフロー・巡回・問診 | self-automation | 委託の関所で断る | `origin: "self-automation"` (`src/morning/*`、`src/scheduler/cron-scheduler.ts`、`src/scheduler/agent-fallback.ts`、`src/director/*`、`src/delegation/partial-requeue.ts`、HTTP 経由のナレッジフロー) |
| クラウド実行 (batch の kicker・`/v1/cloud-work/runs`) | self-automation | 投入の前に断る | `CloudWorkRuntime.submit` (`cloud_personal_contract_refused`) |
| 日次カイゼン・依存関係点検 (kaizen-daily / deps-sweep-daily) の修正案 (段 4 で変更) | self-automation (無人) | クラウドへ自動で投入しない (`kaizenRuntime` の配線から `createKaizenCloudPorts` を外した)。修正案を `kaizen-fix` の提案にし、`kaizen-proposal` のカードに出す。持ち主が実行 (承認) したときだけ券 `card-approval` で 1 回起動する。実行先は本社 PC (または持ち主が選んだ拠点) で、事業者のクラウドは選べない | `src/scheduler/agent-jobs/kaizen-applier.ts` (`planKaizenApplications`)・`kaizen-runtime.ts`、`src/bootstrap/core.ts`。`CloudWorkRuntime.submitKaizen` の拒否は残る |
| 自動の引継ぎ (トークン閾値の handover)・リポ担当の起動・会話の後継の起動 | self-automation | 後継・担当を起動しない | `SessionSuccessionService` (`origin: "self-automation"`)、`repo-agent-service` (`origin: "self-automation"`)、`cc-ports.startSuccessor` |
| 管制セッション本体・エラーの自動修正 | self-automation | 起動しない | `core.ts` の管制の spawn、`startErrorFixDispatcher` の spawn (`origin: "self-automation"`)。どちらも元から既定 OFF |
| Conflux の実装依頼・経営 (management) の起動 | other | 起動しない | `src/conflux/launch.ts`、`src/management/runtime.ts` (`origin: "other"`) |
| キューの雑務 (chores) | other | CLI を起動する前に run を失敗にする | `ChoresService.tick` |
| Test フォーラムの QA (PR を見つけたときの自動の確認) | self-automation | 委託の HTTP API を使うので起動しない。持ち主が押す起動ボタンは `/v1/admin/spawn-session` で `self` | `src/discord/test-forum-qa.ts` |
| 拠点間の調査 (宛先の PC の `claude -p`) | other | `CONCORDIA_FEDERATION_INQUIRY_ACCEPT=1` でも runner を付けない | `core.ts` の調査 runner の配線 |
| 連合の拠点からのセッションの起動 | other | `/v1/admin/spawn-session` で断る | `launch_via: "federation"` |
| 連合の拠点への本社からの返信の注入・質問への回答 | other (連合の経路) | 拠点の受け口で個人契約のセッションへ渡さず、本社へ「拠点は本社からの操作を受け付けません（W3 まで）」を 1 回だけ返す | `runsOnPersonalContract` (`src/federation/remote-session-site.ts`)。再開の条件は W3 (署名付きの認可) |
| AI セッションからの委託 (MCP の `delegation_invoke`・委託スキル) で、親が持ち主本人のセッションではないもの (親なし・無人起動・他人起点・子会社・相談 API・別アカウント) | self-automation | HTTP の委託 API で断る (下の「委託の扱い」)。持ち主本人のセッションからの委託は個人の依頼として `self` で起動する (2026-12-10 の持ち主の判断)。段 6 の強制が ON のときは、起点の記録が無い親を本人扱いせず、親のセッションごとの秘密が一致しない要求も断る | `resolveDelegationOrigin`・`isOwnerPersonalSession` (`requireExplicitSelf`)、`src/personal-contract/session-secret.ts` |

止めた設定 (依頼窓口・Genius の自動回答) は、設定画面で実効値 (OFF) を表示し、保存値と理由を添える (`SettingDefinition.effectiveOverride`、`ResolvedSetting.storedValue` / `effectiveNote`)。

### 新しい定義での区分

上の表を 2026-12-19 の定義で分けたもの (設計書の「T9a の一覧の読み替え」)。持ち主が決めたのは C のうちカイゼンと出し手の依頼 (dots の判断) だけで、その 2 つは段 4 で提案に積む形にした。ほかの区分の扱いは未決で、コードは T9a のまま止めている。

| 区分 | 該当する行 | 扱い |
|---|---|---|
| A. 鎖を継ぐもの | 自動の引継ぎ・会話の後継、Goal & Go の自動継続、停滞時の注入・委託の watchdog、委託の継続と状態の通知、Revisor の結果、コンパクションの再注入、部分の再委託 | 方針は「元の鎖の値を引き継ぎ、有人・本人の仕事の続きなら止めない」。コードは T9a のまま (Lictor に接続したセッションへの inject は関所の対象外。下の「Lictor に接続したセッション」) |
| B. 持ち主が中身を決めた定時 | 定時実行 (cron) のうち、持ち主が内容と時刻を決めたもの | 未決 (設計書の未決 1)。T9a のまま止める |
| C. AI が中身を決めるもの | 日次カイゼン・依存関係点検、出し手の依頼 | 決定。提案に積み、朝の確認で持ち主が実行する (段 4・5) |
| C (残り) | オートループと共有バックログの自動取得、好奇心の散歩、ナレッジフロー、巡回・問診、エラーの自動修正、dots 失敗時の代行、管制セッション本体 | 未決 (設計書の未決 2)。T9a のまま止める |
| D. 他人起点 | 子会社の窓口、依頼窓口に人が書いた依頼、バグ報告の仕分け、GitHub Issue の修正、Conflux・経営の起動、連合の拠点 | 変えない |

### 鎖の根元 (段 6)

設計書の「なりすましの穴」1 (起点の記録が無いセッションが本人扱い) と 2 (親セッション ID を名乗れる) を塞ぐ。Lictor の変更を伴う (Lictor の PR #4710、`src/session-secret.ts` ほか)。

- **セッションごとの秘密**: `POST /v1/sessions` の新規登録で Concordia が 32 バイトの乱数を発行し、応答 (`session_secret`) で 1 回だけ返す。保存は SHA-256 のハッシュ (`metadata.session_secret_hash`) だけで、セッションの応答には出さない (`stripSecretSessionMetadata`)。Lictor は、そのセッションとして出す要求 (委託・クラウド投入・タスクの作成) にヘッダー `x-concordia-session-secret` で添える。照合は定数時間比較 (`verifySessionSecret`)。
- **本人の印**: 持ち主が端末で開いたセッションを Lictor が登録するとき、env `CONCORDIA_OWNER_STAMP` (32 文字以上、起動時に取り出して env から消す) の値をヘッダー `x-concordia-owner-stamp` で添える。Cc の起動の記録 (`launchOrigin`) を持たない登録で印が一致したときだけ、`launch_origin = self` と `owner_stamp_verified = true` を残す (`resolveDirectSessionOwnerStamp`)。
- **強制の切り替え**: 設定 `session.enforce_session_secret` (env `CONCORDIA_ENFORCE_SESSION_SECRET`、既定 OFF)。OFF の間も秘密の発行と印の記録は行い、照合では断らない (今までどおり動く)。すべてのセッションが秘密と印を送るようになってから ON にする。ON のとき、起点の記録が無いセッションを本人扱いせず (`isOwnerPersonalSession` の `requireExplicitSelf`)、委託は秘密が合わなければ `self-automation`、クラウド投入とタスクの作成 (`src/api/taskflow-actio.ts`) は `session_secret_invalid` (403) で断る。
- Cc が起動する子プロセスの env から、本人の印・セッションの秘密・リモート呼び出し元トークン・ウィジェット呼び出し元トークン・Tendentia 呼び出し元トークンの env を外す (`src/control/spawner.ts`)。
- 実装は作業ブランチ `feat/session-secret-owner-stamp` (Revisor の local PR、審査中)。Lictor の側は main に入ったが、稼働中のチェックアウトへの反映は人間が行う。

### 残量による振り分け

**設計 §5 の上書き: 残量の自動配分は持ち主本人のセッション（origin=self）に限り可（2026-12-06 持ち主の判断）。** 設計 v0.4 §5 は「Cc が個人契約残量で自動配分・交代」を禁止していたが、持ち主本人の作業を本人の契約の残量で振り分けるのは認める。他人起点・無人・組織の処理を個人の残量で振り分けるのは不可。設計の文書にも同じ上書きを書いた。

- 委託のモデル tier の選定と Opus → agy の振り替えは `origin === "self"` のときだけ残量を読む (`personalQuotaRoutingAllowed`、`src/delegation/service.ts`)。
- 雑談巡回 (Cc 自身の推論) は残量を読まず、別アカウントのキーの有無だけで Haiku / Luna を選ぶ (`src/rules/patrol-text-runner.ts`、CC-PATROL-10)。
- GitHub Issue の修正 (他人起点) は残量で選ばず、本文のモデル指定が無ければテンプレ既定にする (`src/github/model-resolver.ts`)。
- 持ち主の Session フォーラムの投稿からのモデルの提案 (`suggestForumModelFromUsage`) は本人の作業なので残す。

## 残す機能 (`origin=self`)

- 持ち主の Session フォーラムの投稿・`/spawn`・Slack の起動と `/co-spawn`・WebUI の起動と委託ページ・Test フォーラムの起動ボタン (`/v1/admin/spawn-session`)。入口で押した人を持ち主の判定で引き直す (T4)、WebUI は管理トークン (T5)。委託の HTTP API は通さない。
- 持ち主の質問の回答で再開する委託 (`ask-resume`。元の run が `self` で回答者が持ち主のとき)。
- 許可リストの inject (持ち主の発言・WebUI の入力・起動に付く配信・セッション終了の指示・持ち主の引継ぎの配信)。
- Discord からの PowerShell (`2c95316`): 持ち主だけ (T4) で、AI を動かさない。
- セッション終了時の Revisor への自動提出 (`workflow.revisor_auto_submit_enabled`): AI の推論ではなく決定的な提出。設定で持ち主が止められる。
- チーム相談の自動返信・スプリントの対話・デイリーの要約: 既にワンショットの別アカウント (API キー) で動く (T3)。キーが無ければ動かない。
- 持ち主が起こす引継ぎ・再起動・fork・予算超過からの再開・雑務の Continue。

## 個人プロダクト (`self-automation` を個人契約で動かす例外)

持ち主が「自分の用途の処理」と決めた起動だけを、名前で `PERSONAL_PRODUCT_LAUNCHES` (`src/personal-contract/launch-origin.ts`) に載せる。
`decidePersonalContractRoute` は `personalProduct` がこの一覧にあり、起点が `self-automation` のときに `personal` を返す (別アカウントより先に選ぶ)。
`other` (他人・組織・連合・Cc 自身の推論) は一覧にあっても断る。inject の関所は変えない。委託の関所 (`personalContractDelegationGate`) が通すのは `tendentia-grok` の 8 つの委託名だけで、Gen5 の名前は委託では通らない。セッションの起動 (`spawnSession`) は Cc 内部の起動に限って名乗り (`SpawnRequest.personalProduct`、HTTP からは渡せない) を `personalContractLaunchRefusal` へ渡し、一覧にある名前だけ通す。

| 名前 | 起動 | 決定 |
|---|---|---|
| `gen5-calliope` | Gen5 ループの Calliope のスキル (振り分け・潮流の開閉・仕様の同期) を個人ログインの `claude -p` で 1 回走らせる (ツール無し、[gen5-flow-driver](gen5-flow-driver.md)) | neco 2026-12-13「カリオペの実行は個人プロダクトとして OK」 |
| `gen5-implement` | Gen5 ループで Cc が Actio のタスクを実装させる対話セッション (ソロモード、作業ツリーを作って起こす。[gen5-flow-driver](gen5-flow-driver.md) CC-GEN5-DRIVE-09) | neco 2026-12-14「よい」 |
| `tendentia-grok` | Tendentia (トレンド解析) が Grok に頼む 8 つの委託。呼び出し元トークンで本物の Tendentia からの要求だと確かめ、画面を開かずに公式の Grok CLI を 1 回動かす ([tendentia-grok-delegation](tendentia-grok-delegation.md)) | K.M. 2026-12-25「1」(Tendentia だけを名指しで足し、なりすましの確認も付ける) |

足すときは持ち主の決定をこの表に書き、純関数のテスト (`launch-origin.test.ts`) の一覧の固定も一緒に直す。

## 技術相談の扱い

技術相談は T9b で API の直接呼び出しへ移した (組織名義のキーで動く `consult-api` のセッション。[別アカウントのセッション](separate-account-session.md))。個人契約 (CLI ログイン) の起動ではないので、T9a の起点の判定は掛けない。T9a で置いていた一時的な例外 (`tech-consultation-until-t9b`) は外した。

- プロジェクトを持たない相談部署への起動は、相談として API で起動するか (`projectlessConsult.kind === "consult-workspace"`) が決まってから判定する。API で起動するものは起点で断らない。依頼者は T9b の受付の控え (`consult_intake_voucher`) で確かめ、HTTP の本文が名乗る ID は信用しない (T9b)。
- API で起動しない要求 (相談部署でない部署、作業領域を指定して CLI に落ちる要求) は、ほかの起動と同じく起点で断る。
- inject の関所は個人契約の CLI セッションにだけ掛ける。`consult-api` のセッションと、Cc が別アカウントの印 (`metadata.account = "separate"`) を付けたセッションは対象外 (`targetRunsOnSeparateAccount`)。Lictor に接続したセッションも対象外 (上の「Lictor に接続したセッション」)。`consult-api` への続きの発言は、T9b の仕組み (登録した相談依頼者の発言だけを API へ渡す、`consult-api-runner`) が絞る。この経路は eventBus の購読で受けるので、T9a の関所 (`canDeliverInject`) の判定に左右されない。
- HTTP から `discord:` の出所で続きの発言を渡すには、ほかのセッションと同じく内部トークンが要る (Discord の Bot は付けて送る)。

## 委託 (delegation) の扱い

委託は人を介さずに個人契約のセッションを起動する。§6 の `self` の条件 (本人の操作が直接の引き金・1 操作 1 入力・間に自動処理を挟まない) に照らして、次のとおり扱う。

- **持ち主本人のセッションから AI が呼ぶ委託は、個人の依頼として `self`。** 2026-12-10 の持ち主の判断 (「個人の依頼であればよしとする」) で、§6 の「連鎖」の扱いをこの経路について上書きした。持ち主本人のセッションとは、起動の起点 (`launch_origin`) が `self` か記録が無く (持ち主が端末で直接開いた)、`subsidiary_id`・`consult_api`・`account = separate` を持たないもの。委託の子は `launch_origin = self` を持つので、子からの委託も同じく通る。段 6 の強制 (`session.enforce_session_secret`) が ON のときは、記録が無いセッションを本人扱いせず (本人の印で `self` を残したものだけが本人)、親のセッションごとの秘密 (`x-concordia-session-secret`) の一致も求める (上の「鎖の根元 (段 6)」)。
- **それ以外の AI セッションが MCP / HTTP で呼ぶ委託は `self-automation`。** 親の無い呼び出し・無人起動や他人起点の親・子会社を名乗る委託は、別アカウントで動かすまで止める。HTTP の API は利用者ごとの認証が無く (C8)、body の `origin` / `triggered_by` は誰でも書けるので、自己申告では `self` にしない。親セッション id (Lictor が刻印する `x-concordia-session-id` など) は、段 6 の強制が OFF の間は loopback の呼び出し元を信頼する前提で読む。ON にすると、親のセッションごとの秘密が一致したときだけ親として扱う。
- **持ち主の直接の操作 1 回 = 1 委託は `self`。** 持ち主が WebUI・Session フォーラム・`/spawn`・`/co-spawn` から委託テンプレートを起動するとき (`/v1/admin/spawn-session` のテンプレ起動。起点は入口で決まる) と、持ち主の回答による `ask-resume` はこれに当たり、個人契約で起動する。
- **委託の子が持つ host access** (`SATELLES_CODEX_SANDBOX=danger-full-access` を operator が設定したときに委託 run の Codex へ渡す枠なし) は、`origin=self` の委託 run に限る (`isTrustedCodexHostLaunch`)。T5 で Excubitor の catalog の既定からこの値を外したので (`excubitor.catalog.yaml` の Concordia の env に `SATELLES_CODEX_SANDBOX` は無い)、既定ではどの委託にも渡らない。operator が明示したときも、無人・他人起点の run には渡らない。

## 不変条件 (無人起動と本人の券、2026-12-19)

設計書の不変条件 (案) を、実装したファイルと対応づけて移したもの。ファイルはリポジトリの根からの道筋で書く。段 5・段 6 のファイルは、作業ブランチ `feat/morning-digest` / `feat/session-secret-owner-stamp` (Revisor の local PR、審査中) にあり、main に入るまでは main に無い。

| ID | 内容 | 実装 |
|---|---|---|
| CC-UL-INV-01 | 無人であることだけを理由に起動を断らない。無人の依頼は提案として貯め、承認で動かす。断るのは他人起点の関所だけ。ただし区分 B と C の残りは、持ち主が決めるまで T9a のまま止める (設計書の未決 1・2) | `src/scheduler/agent-jobs/kaizen-applier.ts`、`src/api/desk-agent-intake.ts`、`src/launch-proposals/service.ts` |
| CC-UL-INV-02 | 「本人」は「本人の証拠」の表にあるものだけで決める。要求の本文の名乗りでは決めない | `src/personal-contract/launch-actor.ts` (`resolveLaunchOrigin`)、`src/api/launch-origin-request.ts` (券の ID を HTTP から読まない)、`src/personal-contract/owner-ticket.ts` (`evidenceAllowedForIssuedVia`)、`src/api/sessions/shared.ts` (保護キー) |
| CC-UL-INV-03 | 証拠の無い要求は無人として扱う。本人に格上げしない | `src/personal-contract/launch-actor.ts`、`src/api/desk-agent-intake.ts` (`parseAgentProposalIntake`。`owner_ticket`・`approved` などの未知の項目は 400)、`src/personal-contract/delegation-origin.ts` |
| CC-UL-INV-04 | 券 1 枚は起動 1 回にだけ使える。使用済みにするのは起動より先で、同じ指示・承認の再送でも券と起動は増えない | `src/personal-contract/owner-ticket-service.ts`、`src/db/owner-tickets-repo.ts`、`src/db/owner-tickets-migration.ts` (migration 187)、`src/launch-proposals/service.ts`、`src/launch-proposals/owner-ticket-launch-adapter.ts`、`src/control/pending-delegation-spawns.ts` |
| CC-UL-INV-05 | 券は本人の証拠がある指示・承認の処理の中でだけ作る。外へ渡す値を持たず、券だけを作る口を外へ出さない | `src/personal-contract/owner-ticket.ts`、`src/personal-contract/owner-ticket-service.ts`、`src/api/owner-tickets.ts` (読み取りだけ)、`src/launch-proposals/launch-port.ts` (`ProposalLaunchPort`) |
| CC-UL-INV-06 | 指令ブリッジから来た出し手の依頼は、本文に何が書いてあっても、承認まで起動しない | `src/api/desk-agent-intake.ts`、`src/api/agent-instructions.ts` |
| CC-UL-INV-07 | カイゼンの提案と、本人の証拠が無い出し手の依頼は、持ち主が承認するまで起動しない | `src/scheduler/agent-jobs/kaizen-applier.ts`・`kaizen-runtime.ts`、`src/api/desk-agent-intake.ts`、`src/launch-proposals/proposal-domain.ts` (`issuedViaForProposalKind`) |
| CC-UL-INV-08 | 実行 (指示・承認) と見送りは、本人の証拠がある要求だけが行える | `src/api/launch-proposals.ts` (管理トークン。`src/api/register-core.ts` の `authorizeAdminWrite`)、`src/api/owner-entry.ts` (ウィジェット呼び出し元トークン + 端末の鍵)、`src/api/remote-owner-entry.ts` (リモート呼び出し元トークン) |
| CC-UL-INV-09 | 提案のカードの捌きを dots に渡さない (提案のカード 3 種を `card_triage` と個別の催促から外す) | 段 5: `src/control-cards/card-domain.ts` (`PROPOSAL_CARD_SOURCES`)、`src/control-cards/card-triage-policy.ts` (`filterTriageEligibleCards`・`validateTriageResult`)、`src/control-cards/card-triage-dispatch.ts`、`src/control-cards/reminder-policy.ts` |
| CC-UL-INV-10 | 券・提案の保存先を読めないときは断る。無人や別の実行先へ黙って落とさない | `src/personal-contract/owner-ticket-service.ts` (`owner_ticket_unavailable`)、`src/launch-proposals/service.ts`・`repository.ts` (`launch_proposal_unavailable`)、`src/api/launch-proposals.ts` (503・拠点が使えなければ 409)、`src/launch-proposals/site-target-policy.ts` |
| CC-UL-INV-11 | ウィジェットの書き込みは、本人の Tailscale のログインと端末の鍵の両方が一致した要求だけ受ける。鍵が未発行・失効なら全部断る | `tools/widget-bridge.mjs` (ログイン)、`src/api/owner-entry.ts`、`src/owner-widget-entry/device-key-service.ts`・`device-key-domain.ts`・`device-key-repo.ts`、`src/db/owner-widget-entry-migration.ts` (migration 189) |
| CC-UL-INV-12 | ウィジェットの書き込みは `request_id` ごとに 1 回だけ実行する。再送は最初の結果を返す | `src/owner-widget-entry/receipts-repo.ts` (`owner_entry_receipts`)、`src/api/owner-entry.ts`。本人のリモート MCP の口 (`src/api/remote-owner-entry.ts`) も同じ表を使う |
| CC-UL-INV-13 | ウィジェット呼び出し元トークンは本人の入口の口でだけ効く。端末の鍵とトークンの平文を保存・ログ・応答に出さない (発行の応答を除く) | `src/shared/widget-caller-token.ts`、`src/owner-widget-entry/device-key-domain.ts` (SHA-256 のハッシュだけ保存)、`src/api/owner-device-keys.ts`、`tools/widget-bridge.mjs`、`src/db/credential-distribution.ts` |
| CC-UL-INV-14 | ウィジェットから追加の指示を渡せるのは持ち主本人のセッションだけ | `src/owner-widget-entry/owner-entry-policy.ts` (`isOwnerPersonalSession`)、`src/personal-contract/inject-origin.ts` (`owner-widget`) |
| CC-UL-INV-15 | 実装カードの実行は、選んだ工程 (設計・実装・反証の 1 つ以上) を保存してから起動する。選ばなかった工程を司令塔に行わせない | `src/launch-proposals/proposal-domain.ts` (`validateStages`)、`src/launch-proposals/service.ts`、`src/db/launch-proposals-migration.ts` (migration 188) |
| CC-UL-INV-16 | 司令塔への依頼文は選んだ工程から決まった文面で組み立てる。同じ選択からは同じ文面になる | `src/launch-proposals/commander-prompt.ts` |
| CC-UL-INV-17 | 反証は実装したセッションとは別のセッションが行い、dots と Astra には任せない | `src/launch-proposals/commander-prompt.ts` (依頼文で指示する。別のセッションであることをコードで確かめる仕組みは無い) |
| CC-UL-INV-18 | 出し手は同列に扱う。券の作り方は依頼が通ってきた経路の証拠で決め、出し手の名前では変えない | `src/agent-instructions/instruction-policy.ts` (`INSTRUCTION_AGENTS`・`isInstructionAgent`。受け口と鍵は共用)、`src/api/desk-agent-intake.ts`、`src/remote-owner-entry/policy.ts` |
| CC-UL-INV-19 | 券は、仕事を動かすマシンの Concordia が、そこで確かめた本人の証拠から作る。別のマシンが作った券で起動しない | `src/federation/protocol.ts` (`proposal-offer` は券の項目を拒否)、`src/federation/site-proposal-policy.ts`、`src/launch-proposals/site-target-policy.ts`・`service.ts`、`src/db/launch-proposals-site-target-migration.ts` (migration 190) |
| CC-UL-INV-20 | 本社が拠点へ渡すのは提案まで。本社からの指令だけで拠点の個人契約を動かさない | `src/federation/site-proposal-wiring.ts`、`src/federation/protocol.ts`、J7 の関所 (`src/federation/remote-session-wiring.ts`・`remote-session-site.ts`、`launch_via: "federation"` は `other`) |

## まだやっていないこと

- 区分 B (持ち主が中身を決めた定時) と C の残り (カイゼンと出し手の依頼以外の無人の仕事) の扱い (設計書の未決 1・2)。決まるまで T9a のまま止める。
- Discord・Slack からの指示・承認で券を作ること。券を作る入口は Web (WebUI の `/control`・本人のウィジェット) と本人のリモート MCP だけ。
- 段 6 の強制の ON。すべてのセッション (Lictor) が秘密と本人の印を送るようになってから、持ち主が設定で ON にする。
- 本人のリモート MCP の直接の起動 (Duet が `/v1/admin/spawn-session` をリモート呼び出し元トークン付きで叩く経路) は券を通らず `self` になる。残すか閉じるかは未決 (設計書の未決 9) で、手を入れていない。
- 券と司令塔の起動を Nexus へ移すこと。今は Concordia の中にあり、`ProposalLaunchPort` の向こうを差し替えれば移せる形にしてある。Nexus の側は [Nexus の作業指示](../plan/tasks/2026-12-19-nexus-missing-parts.md)。
- ウィジェットでの朝の確認 (提案の一覧と実行・見送り)。
- 別アカウントで対話セッション・委託を起動する経路 (相談以外)。T9b は相談を API で動かす形にしたが、対話セッション・委託の別アカウント化は残る (`SEPARATE_ACCOUNT_SESSION_ROUTE_WIRED` は `false` のまま)。
- Lictor が端末で答えた回答を Cc に記録する要求 (`postAnswerQuestion`) と、委託の親 (AI のセッション) が子の質問に答える要求は、管理トークン・内部トークンを持たないので、回答の受け口で断られる。Lictor の側は回答の記録をあきらめて「解決」だけを送る (従来の代替の動き)。委託の親は 401 を受けるので、`escalate-question` で人へ上げるしかない (親へ送る案内の文 `buildDelegationQuestionRelayText` は、まだ `answer-question` を先に案内している)。Lictor にトークンを持たせるか、案内の文を直すかは別に決める。
- 利用者ごとの認証 (C8)。T9a では内部トークンで「Bot の adapter の要求か」までを確かめる。内部トークンを持つプロセス (backend 本体・chat-worker) の中の不具合で別人の ID を付けることは防げない。
- 個人 AI 予算・会社ごとのセッション上限は、別アカウントの予算として作り直す。設計は [組織キー予算](org-key-budget.md) (F18、2026-12-09)。
  個人 AI 予算と月次予算は外し (B10)、同時セッション上限は組織キーのセッションだけを数える形にする (B11)。
- オートループの設定画面・API は今も ON にできる (巡回は始まらない)。F18 の B11 で、画面に実効値 (OFF) と理由を出し、書き込みに管理トークンを求める (持ち主の判断 D9)。
- 他人が割り当てた Issue の「通知だけ」の配線 (Actio の claim の制限は D4)。今は起動を断るだけ。
- 起点は run の行ではなくセッションの metadata (`launch_origin`) に残す (DB の列を足さない)。

## 検証

- `src/personal-contract/*.test.ts`: 起点の判定 (`resolveLaunchOrigin`)、inject の許可リストの固定、残量の振り分けの可否。
- `tests/personal-contract-launch-routes.test.ts`: `/v1/admin/spawn-session` は管理トークン・内部トークン付きの持ち主の行為者だけ通し、行為者の無い要求 (401)・内部トークンの無い行為者・持ち主でない人・連合の起動を断る。fork と `web-ui` の inject は管理トークン、`discord:`/`slack:` の出所は内部トークンが要り、プロセス内の出所は HTTP から名乗れず、Enter キーの出所は内部トークンが要り本文が Enter キーのときだけ。
- `tests/projectless-consult-spawn.test.ts`: 持ち主でない依頼者の相談も API の相談として起動し、相談でない部署への同じ依頼は起点で断る。
- `tests/personal-contract-launch-routes.test.ts`: 断った要求は依頼者の記録を書かない。
- `src/federation/remote-session-site-parity.test.ts`・`src/personal-contract/session-contract.test.ts`: 本社からの返信・回答は、持ち主の ID の出所でも個人契約のセッションへ渡らず、断りは 1 回だけ返る。consult-api と別アカウントのセッションは個人契約ではない。
- `src/personal-contract/session-contract.test.ts` (`sessionExemptFromInjectGate`): Lictor に接続したセッション (wrap・attach) は inject の関所の対象外。Lictor の無い個人契約のセッションと見つからない宛先には掛ける。
- `src/api/sessions/qa-actor.test.ts`・`tests/personal-contract-launch-routes.test.ts`: 許可応答と回答は、管理トークンか、内部トークン付きで持ち主が押した要求だけを受ける。
- `src/federation/session-mirror.test.ts`: 映した投稿への本社からの返信・回答も、個人契約のセッションへは渡らない。
- `src/shared/internal-actor-token.test.ts`: env が無ければ本体は 32 バイトの乱数でトークンを作り env に入れない。作った値で同じプロセスの Bot の要求が照合を通る。env があればそれを使って env から消す。env の値なしの chat-worker は照合に落ち、起動ログの警告で分かる。
- `src/delegation/service.test.ts`・`tests/personal-contract-delegation-api.test.ts`: 委託の関所と HTTP の委託 API。
- `src/control/spawner.test.ts`: `self` 以外と `origin` の無い要求を断る。`self` 以外の委託 run に `danger-full-access` を渡さない。
- `src/taskflow/ask-detach.test.ts`: 元の run と回答者で `ask-resume` の起点が決まる。
- `src/chores/*.test.ts`・`tests/chores-wiring.test.ts`: キューの雑務と Continue の拒否。
- `src/subsidiary/gate.test.ts`・`src/cloud-work/runtime-service.test.ts`・`src/control/succession/*.test.ts`: 子会社の依頼・クラウドの投入・自動の引継ぎを断る。持ち主の引継ぎは通る。
- `src/admin/runtime-settings.test.ts`・`tests/config.test.ts`: Genius の自動回答・依頼窓口・停止 nudge が既定 OFF。DB に ON が残っていても実効値は OFF。

2026-12-19 の改訂 (段 1〜6・8・9) の検証:

- `src/personal-contract/owner-ticket.test.ts`・`owner-ticket-service.test.ts`・`src/db/owner-tickets-repo.test.ts`・`src/db/owner-tickets-migration.test.ts`: 同じ提案・同じ `request_id` で券は 1 枚 (同時の呼び出しでも)、使用済みの券で 2 回目の起動をしない、保存先の失敗は `owner_ticket_unavailable`、種類と証拠の組。
- `src/personal-contract/launch-actor.test.ts`・`src/api/owner-tickets.test.ts`・`tests/personal-contract-launch-routes.test.ts`: 券の ID でだけ `self` になり、HTTP の本文・ヘッダーに何を書いても券ができない・`self` にならない。
- `src/launch-proposals/service.test.ts`・`proposal-domain.test.ts`・`commander-prompt.test.ts`・`src/api/launch-proposals.test.ts`・`src/control-cards/launch-proposals-cards.test.ts`: 工程の検証、依頼文の固定、実行の 2 回押しで起動 1 回、`launch_failed`、管理トークンの無い要求の拒否、カードの開閉。
- `src/api/owner-entry.test.ts`・`src/api/owner-device-keys.test.ts`・`src/owner-widget-entry/device-key.test.ts`・`src/shared/widget-caller-token.test.ts`・`src/personal-contract/inject-origin.test.ts`・`tools/widget-bridge.test.mjs`: ウィジェットの入口 (段 3)。
- `src/api/desk-agent-intake.test.ts`・`src/scheduler/agent-jobs/kaizen-applier.test.ts`・`kaizen-runtime.test.ts`・`src/agent-instructions/instruction-policy.test.ts`: 出し手 5 つのどの名前でも起動せず提案だけができる、カイゼンはクラウドへ投入しない、承認で 1 回だけ `card-approval` で起動 (段 4)。
- `src/api/remote-owner-entry.test.ts`・`src/remote-owner-entry/policy.test.ts`: トークンが一致した要求は承認なしで 1 回だけ `remote-instruction` で起動し、起動が `ProposalLaunchPort` を通る (段 9)。
- `tests/federation-site-proposal-target.test.ts`・`src/federation/site-proposal-policy.test.ts`・`src/launch-proposals/site-target-policy.test.ts`: 本社から渡した提案だけでは拠点で起動しない、券は拠点の `owner_tickets` にだけできる、未接続の拠点を黙って本社 PC で動かさない (段 8)。
- 段 5 (`feat/morning-digest`): `src/launch-proposals/morning-digest.test.ts`・`src/control-cards/policies.test.ts`・`use-cases.test.ts`・`web/src/pages/control/MorningCheckSection.test.tsx`。
- 段 6 (`feat/session-secret-owner-stamp`): `src/personal-contract/session-secret.test.ts`・`delegation-origin.test.ts`・`src/shared/owner-stamp-token.test.ts`・`src/api/sessions/shared.test.ts`・`src/api/cloud-work.test.ts`・`src/api/taskflow-actio.test.ts`・`tests/personal-contract-delegation-api.test.ts`・`tests/lictor-session-secret-integration.test.ts` (登録・inject・起動時の env・セッションのイベント・WebSocket の再現)。
