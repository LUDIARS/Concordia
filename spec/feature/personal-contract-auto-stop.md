# 個人契約での自動起動の停止 (T9a)

**Requirement ID: `SPEC-CC-PERSONAL-CONTRACT-AUTO-STOP`**

- 正本: [分散実行の設計 v0.4](../plan/2026-12-05-distributed-execution-design.md) 第 1 部 §5・§5.1・§6、第 3 部「既定 ON の自動処理」
- 原則: [持ち主の権限で動く](../architecture/owner-authority-principles.md)
- 関係: [ワンショットの別アカウント固定](separate-account-one-shot.md) (T3)、[持ち主の識別](../setup/owner-principal.md) (T4)、管理トークン (T5)

## 目的

個人契約 (その PC の Claude / Codex の CLI ログイン) で、持ち主本人の直接の操作ではない AI の起動・入力が起きないようにする。他人起点 (`other`) と無人 (`self-automation`) の処理は別アカウント (組織名義の API キー) で動かす。別アカウントで対話セッション・委託を起動する仕組みは T9b で作るので、それまでは **止める** (既定 OFF・起動前に拒否)。個人ログインへは落とさない。

## 起点 (`origin`)

| 起点 | 意味 | 個人契約で |
|---|---|---|
| `self` | 持ち主本人の認証済み操作が直接の引き金で、1 操作 1 入力 | 動かす |
| `self-automation` | 本人が設定したものでも、連鎖 (AI の出力や前の処理の完了が引き金)・定時・再試行・リアクション起点・自動継続・停滞時の注入 | 止める |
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
| 委託の起動 | `DelegationService` の `runDefinition` で `refuseLaunch` (本番は `personalContractDelegationGate`) が `origin !== "self"` を断る。run 行を作らず、spawn もしない。prompt を作るだけ (`spawn: false`) は対象外 | `src/delegation/service.ts`、配線は `src/bootstrap/core.ts`・`src/chat-worker.ts`・`src/workflow-worker.ts` |
| セッションの起動 | `SpawnRequest.origin` は必須。`spawnSession` は cwd の検証より前に `self` 以外を断る。型を外れて `origin` が無い要求も断る (fail-closed)。委託の launcher は run の起点を必ず渡す (キューから後で起動する run も同じ判定を通る) | `src/control/spawner.ts`、`src/delegation/launcher.ts` |
| 走っているセッションへの inject | inject の関所 (`eventBus.registerInjectGate`) で、許可リストの出所だけを個人契約のセッションへ渡す。Lictor に接続したセッションには掛けない ([Lictor に接続したセッション](#lictor-に接続したセッション))。関所は HTTP の listen より前に登録する (起動直後の inject も通さない) | `src/bootstrap/core.ts` (`personalContractInjectAllowed`・`sessionExemptFromInjectGate`) |
| HTTP の委託 API | `/v1/delegation/invoke` は body の起点の自己申告を使わない。管理トークン・内部トークン付きの持ち主の操作、または親が持ち主本人のセッション (個人の依頼) なら `self`、それ以外は `self-automation` (下の「委託の扱い」) | `src/api/delegation.ts`、`src/personal-contract/delegation-origin.ts` (`resolveDelegationOrigin`) |

### 入口ごとの起点

| 入口 | 起点 | 場所 |
|---|---|---|
| `POST /v1/admin/spawn-session` (Session フォーラム・`/spawn`・Slack の起動・`/co-spawn`・WebUI の起動と委託ページ・Test フォーラムの起動ボタン・コントロールパネル・ナレッジ検索の試行) | `resolveLaunchOrigin`。Discord・Slack は押した人の ID を内部トークン付きで、WebUI は管理トークンを付ける | `src/api/register-core.ts`、`src/api/launch-origin-request.ts` |
| 連合の拠点の起動 (`remote-session-wiring`) | `other` (`launch_via: "federation"`)。T7 の照合が入っても、別アカウント化までは個人契約で起動しない | `src/federation/remote-session-wiring.ts` |
| 連合の拠点への本社からの返信・回答 (`ingress`) | 連合の経路から来たという事実で断る (出所の `discord:<ID>` では判定しない)。J7: W3 までは本社から拠点を操作しない | `src/federation/remote-session-site.ts` |
| `POST /v1/admin/spawn-session` を本人のリモート MCP <a id="SPEC-PERSONAL-CONTRACT-REMOTE-CALLER"></a> (Excubitor の spec/feature/remote-mcp-duet.md) から呼ぶ | リモート呼び出し元トークンが一致したときだけ `self` (K.M. さん 2026-12-12: Duet は本人の個人ツールで、リモート MCP は本人の Access ログインと OAuth を確かめてから呼ぶ)。トークンは env `CONCORDIA_REMOTE_CALLER_TOKEN` (32 文字以上、起動時に取り出して env から消す。無ければ受けない)。管理トークンと違い、起動以外の口 (fork・inject・設定) には効かない | `src/shared/remote-caller-token.ts`、`src/api/launch-origin-request.ts` (`acceptRemoteCaller`) |
| `POST /v1/spawn` (トークン付きのローカル起動) | 管理トークンが一致したときだけ `self`。行為者の自己申告は受けない。それ以外は `self-automation` で断る | `src/api/spawn.ts` |
| `POST /v1/sessions/:id/fork` (WebUI) | 管理トークンが一致したときだけ `self`。子の metadata に `launch_origin` を残す (`launch_origin`・`account` はセッションの開始・更新の API から書けない保護キー) | `src/api/sessions/lifecycle.ts` |
| `POST /v1/sessions/:id/handover`・`/relictor` | `resolveLaunchOrigin` (WebUI はトークン、Discord の `/handover`・`/relictor` は押した人)。後継の起動の前に断る | `src/api/sessions/end.ts`、`SessionSuccessionService` |
| 自動の引継ぎ (トークン閾値) | `self-automation`。`SessionSuccessionService.relictor`/`handover` は起点を必須の引数に取る | `src/control/succession/auto-succession-watcher.ts` |
| `ask-resume` (委託の子の質問への回答で再開) | 元の run が `self` で、かつ回答者が持ち主のときだけ `self` で再開する。回答者は `question.answered` の `answerer` (Discord・Slack が付ける) | `src/taskflow/ask-detach.ts` (`askResumeOrigin`) |
| 雑務 (chores) の Continue | 押した人 (WebUI はトークン、Discord は ID) の起点で判定し、起動の前に断る | `src/api/chores.ts`、`src/chores/service.ts` |
| キューの雑務の実行 | 依頼者を確かめられないので `other`。CLI を起動する前に run を失敗にする | `ChoresService.tick` |
| クラウド実行の投入 (`/v1/cloud-work/runs`・定時の kicker) | `self-automation`。投入の前に `cloud_personal_contract_refused` で断る | `src/cloud-work/runtime-service.ts` (`submit(scope, input, origin)`) |
| 技術相談 (プロジェクトを持たない相談部署の起動) | 個人契約の起動ではない (T9b の API の相談)。下の「技術相談の扱い」 | `src/api/register-core.ts`、`src/consultation/api/*` |

### inject の許可リスト

個人契約のセッションへ渡してよい (`self`) 出所は次だけ。一覧は `SELF_INJECT_SOURCES` に置き、「HTTP から名乗れるもの」(`HTTP_SELF_INJECT_SOURCES`) と「プロセスの中だけ」(`PROCESS_ONLY_SELF_INJECT_SOURCES`) に分けてテスト (`inject-origin.test.ts`) で固定する。足すときはこの表と一緒に直す。

HTTP の受け口 (`/v1/sessions/:id/inject`) は、出所の自己申告を次のように確かめる (`httpInjectSourceRefusal`)。

| 出所 | HTTP から受ける条件 |
|---|---|
| `web-ui` | 管理トークンが一致する |
| `discord:…` / `slack:…` | 内部トークンが一致する (Bot の adapter の要求) |
| Enter キーの出所 | 内部トークンが一致し (Bot の adapter の要求)、本文が Enter キーそのもの (`ENTER_KEY_TEXT`) |
| プロセスの中だけの出所 (`cc-session-work-policy`・`cc-project-rules`・`auto:*`・`delegation-prompt`・`handover-handoff-request*`) | 断る (`process_only_inject_source`)。chat-worker がプロセスの中の inject を本体へ取り次ぐ要求 (内部トークン付き) だけは受ける |

| 出所 | 理由 |
|---|---|
| `discord:<id>:…` / `slack:<id>:…` | 持ち主の発言。ID を持ち主の判定で引き直し、持ち主のものだけ。持ち主でない人の発言は `other` |
| `web-ui` (HTTP) | WebUI からの持ち主の入力。受け口で管理トークンを確かめたものだけが名乗れる |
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

再開の条件はすべて **別アカウント化** (T9b で別アカウントの対話セッション・委託の起動経路を作り、`SEPARATE_ACCOUNT_SESSION_ROUTE_WIRED` を外して、`separate-account` の振り分けを各起動側に配線すること)。それまでは設定を ON にしても起動しない。

| 機能 (§5.1 の行) | 起点 | 止め方 | 設定・関数 |
|---|---|---|---|
| 子会社の受付・desk (子会社の窓口) からの自動起動 | other | ガード判定・個人 AI 予算の消費より前に断り、依頼者に「別アカウントへ移すまで止めている」と返す | `processSubsidiaryRequest` (`src/subsidiary/gate.ts`、`SubsidiaryGateDeps.launchRefusal`)。委託は `origin: "other"` |
| 依頼窓口 (本社の desk) からの起動 | other | 既定 OFF。DB に ON が残っていても実効値は OFF で、ON でも起動の前に断る (依頼は `launch_failed` になる)。プロジェクト管制の起動・委託も同じ | `desk.enabled` (既定 `false`、`getDeskEnabled` は実効値)、`createDeskRuntime` の `launch` / 管制の `launch` (`src/desk/runtime.ts`)、`createDeskDelegationPorts.delegate` (`origin: "other"`) |
| バグ報告の仕分け・hotfix の委託 | other | 委託の関所で断る。仕分けは失敗として数え、上限に達すると権限者へ回る (通知) | `src/bootstrap/bounty-runtime.ts` (`origin: "other"`)。inject の出所 `bug-bounty` も渡さない |
| GitHub Issue の修正の委託 | other | 委託の関所で断る (Issue は他人が書いた入力) | `startIssueFix` (`src/github/dispatch.ts`、`origin: "other"`)。workflow `github` は元から既定 OFF |
| Genius の自動回答 (ゴールを止める質問への回答) | self-automation | 既定 OFF。DB に ON が残っていても実効値は OFF。個人契約のセッションには判定まで進めない | `session.goal_stop_question_guard_enabled` (既定 `false`、`getGoalStopQuestionGuardEnabled` は実効値)、`startGoalStopQuestionGuard` の `isActiveSession` (`unattendedInputAllowed`) |
| Goal & Go の自動継続 | self-automation | inject の関所で `auto:goal-and-go` を渡さない | 許可リスト。run ごとの `goal_and_go` の既定は変えていない (inject が届かないので継続しない) |
| 停滞時の注入 (停止セッションの nudge・委託の watchdog) | self-automation | 停止 nudge は既定 OFF。どちらも inject の関所で渡さない | `CONCORDIA_STALL_NUDGE_ENABLED` (既定 OFF、`1` で ON)、`auto:stall-nudge` / `auto:delegation-watchdog` / `delegation:*:watchdog` |
| その他の自動 inject (言語ガード・管制・お伺い・taskflow の分解・委託の継続と状態の通知・Revisor の結果・依頼窓口の通知・コンパクションの再注入) | self-automation | inject の関所で渡さない (許可リストに無い) | `SELF_INJECT_SOURCES` |
| リアクションワークフローからの指示 (🤝 の委託を含む) | self-automation | inject の関所で `reaction-workflow` を渡さない (押した人が本人でも)。ヘッドレス実行は元から停止中 | workflow `reaction` は元から既定 OFF |
| オートループ (スタンピード `9ee4a27`・点検済みタスクの承認待ちなしの委託 `0738d2e`・質問で止まらない着手 `651a716`) と共有バックログの自動取得 | self-automation | 巡回を始めない。委託も関所で断る | `createAutoLoopRuntime().start` (`src/bootstrap/auto-loop.ts`)、委託は `origin: "self-automation"` |
| 朝の Actio 取り込み・定時実行 (cron)・dots 失敗時の代行・好奇心の散歩・部分の再委託・ナレッジフロー・巡回・問診 | self-automation | 委託の関所で断る | `origin: "self-automation"` (`src/morning/*`、`src/scheduler/cron-scheduler.ts`、`src/scheduler/agent-fallback.ts`、`src/director/*`、`src/delegation/partial-requeue.ts`、HTTP 経由のナレッジフロー) |
| クラウド実行 (定時の kaizen-daily / deps-sweep-daily・batch の kicker・`/v1/cloud-work/runs`) | self-automation | 投入の前に断る | `CloudWorkRuntime.submit` / `submitKaizen` (`cloud_personal_contract_refused`) |
| 自動の引継ぎ (トークン閾値の handover)・リポ担当の起動・会話の後継の起動 | self-automation | 後継・担当を起動しない | `SessionSuccessionService` (`origin: "self-automation"`)、`repo-agent-service` (`origin: "self-automation"`)、`cc-ports.startSuccessor` |
| 管制セッション本体・エラーの自動修正 | self-automation | 起動しない | `core.ts` の管制の spawn、`startErrorFixDispatcher` の spawn (`origin: "self-automation"`)。どちらも元から既定 OFF |
| Conflux の実装依頼・経営 (management) の起動 | other | 起動しない | `src/conflux/launch.ts`、`src/management/runtime.ts` (`origin: "other"`) |
| キューの雑務 (chores) | other | CLI を起動する前に run を失敗にする | `ChoresService.tick` |
| Test フォーラムの QA (PR を見つけたときの自動の確認) | self-automation | 委託の HTTP API を使うので起動しない。持ち主が押す起動ボタンは `/v1/admin/spawn-session` で `self` | `src/discord/test-forum-qa.ts` |
| 拠点間の調査 (宛先の PC の `claude -p`) | other | `CONCORDIA_FEDERATION_INQUIRY_ACCEPT=1` でも runner を付けない | `core.ts` の調査 runner の配線 |
| 連合の拠点からのセッションの起動 | other | `/v1/admin/spawn-session` で断る | `launch_via: "federation"` |
| 連合の拠点への本社からの返信の注入・質問への回答 | other (連合の経路) | 拠点の受け口で個人契約のセッションへ渡さず、本社へ「拠点は本社からの操作を受け付けません（W3 まで）」を 1 回だけ返す | `runsOnPersonalContract` (`src/federation/remote-session-site.ts`)。再開の条件は W3 (署名付きの認可) |
| AI セッションからの委託 (MCP の `delegation_invoke`・委託スキル) で、親が持ち主本人のセッションではないもの (親なし・無人起動・他人起点・子会社・相談 API・別アカウント) | self-automation | HTTP の委託 API で断る (下の「委託の扱い」)。持ち主本人のセッションからの委託は個人の依頼として `self` で起動する (2026-12-10 の持ち主の判断) | `resolveDelegationOrigin` |

止めた設定 (依頼窓口・Genius の自動回答) は、設定画面で実効値 (OFF) を表示し、保存値と理由を添える (`SettingDefinition.effectiveOverride`、`ResolvedSetting.storedValue` / `effectiveNote`)。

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
`other` (他人・組織・連合・Cc 自身の推論) は一覧にあっても断る。委託・inject の関所は変えない。セッションの起動 (`spawnSession`) は Cc 内部の起動に限って名乗り (`SpawnRequest.personalProduct`、HTTP からは渡せない) を `personalContractLaunchRefusal` へ渡し、一覧にある名前だけ通す。

| 名前 | 起動 | 決定 |
|---|---|---|
| `gen5-calliope` | Gen5 ループの Calliope のスキル (振り分け・潮流の開閉・仕様の同期) を個人ログインの `claude -p` で 1 回走らせる (ツール無し、[gen5-flow-driver](gen5-flow-driver.md)) | neco 2026-12-13「カリオペの実行は個人プロダクトとして OK」 |
| `gen5-implement` | Gen5 ループで Cc が Actio のタスクを実装させる対話セッション (ソロモード、作業ツリーを作って起こす。[gen5-flow-driver](gen5-flow-driver.md) CC-GEN5-DRIVE-09) | neco 2026-12-14「よい」 |

足すときは持ち主の決定をこの表に書き、純関数のテスト (`launch-origin.test.ts`) の一覧の固定も一緒に直す。

## 技術相談の扱い

技術相談は T9b で API の直接呼び出しへ移した (組織名義のキーで動く `consult-api` のセッション。[別アカウントのセッション](separate-account-session.md))。個人契約 (CLI ログイン) の起動ではないので、T9a の起点の判定は掛けない。T9a で置いていた一時的な例外 (`tech-consultation-until-t9b`) は外した。

- プロジェクトを持たない相談部署への起動は、相談として API で起動するか (`projectlessConsult.kind === "consult-workspace"`) が決まってから判定する。API で起動するものは起点で断らない。依頼者は T9b の受付の控え (`consult_intake_voucher`) で確かめ、HTTP の本文が名乗る ID は信用しない (T9b)。
- API で起動しない要求 (相談部署でない部署、作業領域を指定して CLI に落ちる要求) は、ほかの起動と同じく起点で断る。
- inject の関所は個人契約の CLI セッションにだけ掛ける。`consult-api` のセッションと、Cc が別アカウントの印 (`metadata.account = "separate"`) を付けたセッションは対象外 (`targetRunsOnSeparateAccount`)。Lictor に接続したセッションも対象外 (上の「Lictor に接続したセッション」)。`consult-api` への続きの発言は、T9b の仕組み (登録した相談依頼者の発言だけを API へ渡す、`consult-api-runner`) が絞る。この経路は eventBus の購読で受けるので、T9a の関所 (`canDeliverInject`) の判定に左右されない。
- HTTP から `discord:` の出所で続きの発言を渡すには、ほかのセッションと同じく内部トークンが要る (Discord の Bot は付けて送る)。

## 委託 (delegation) の扱い

委託は人を介さずに個人契約のセッションを起動する。§6 の `self` の条件 (本人の操作が直接の引き金・1 操作 1 入力・間に自動処理を挟まない) に照らして、次のとおり扱う。

- **持ち主本人のセッションから AI が呼ぶ委託は、個人の依頼として `self`。** 2026-12-10 の持ち主の判断 (「個人の依頼であればよしとする」) で、§6 の「連鎖」の扱いをこの経路について上書きした。持ち主本人のセッションとは、起動の起点 (`launch_origin`) が `self` か記録が無く (持ち主が端末で直接開いた)、`subsidiary_id`・`consult_api`・`account = separate` を持たないもの。委託の子は `launch_origin = self` を持つので、子からの委託も同じく通る。
- **それ以外の AI セッションが MCP / HTTP で呼ぶ委託は `self-automation`。** 親の無い呼び出し・無人起動や他人起点の親・子会社を名乗る委託は、別アカウントで動かすまで止める。HTTP の API は利用者ごとの認証が無く (C8)、body の `origin` / `triggered_by` は誰でも書けるので、自己申告では `self` にしない。親セッション id (Lictor が刻印する `x-concordia-session-id` など) は loopback の呼び出し元を信頼する前提で読む。
- **持ち主の直接の操作 1 回 = 1 委託は `self`。** 持ち主が WebUI・Session フォーラム・`/spawn`・`/co-spawn` から委託テンプレートを起動するとき (`/v1/admin/spawn-session` のテンプレ起動。起点は入口で決まる) と、持ち主の回答による `ask-resume` はこれに当たり、個人契約で起動する。
- **委託の子が持つ host access** (`SATELLES_CODEX_SANDBOX=danger-full-access` を operator が設定したときに委託 run の Codex へ渡す枠なし) は、`origin=self` の委託 run に限る (`isTrustedCodexHostLaunch`)。T5 で Excubitor の catalog の既定からこの値を外したので (`excubitor.catalog.yaml` の Concordia の env に `SATELLES_CODEX_SANDBOX` は無い)、既定ではどの委託にも渡らない。operator が明示したときも、無人・他人起点の run には渡らない。

## まだやっていないこと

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
