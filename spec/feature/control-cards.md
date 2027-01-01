---
type: feature
title: "管制カード — 人間のアクション・判断をカードで管理し、捌きとリマインドを dots が担う (Cc v5)"
id: CC-CARDS
service: concordia
domain: control-cards
status: draft
related:
  - plan/2026-11-24-control-session-to-dots.md
  - feature/approval-inbox.md
  - feature/agent-instructions-bridge.md
  - feature/human-request-channel.md
  - feature/control-session.md
  - feature/personal-contract-auto-stop.md
  - plan/2026-12-19-unattended-launch-and-owner-ticket.md
updated: 2026-12-21
---

# 管制カード (Cc v5)

## オーバービュー (UX-CC-W5)

`/control` をナビゲーションの先頭に置く。マクロは稼働セッションをプロジェクト単位でまとめ、各ブロックに件数・作業内容・状態内訳・計画の完了ステップ数 / 総ステップ数と割合を示す。ステップ未登録は分母に含めず、計測できたセッション数を併記する。全件未計測は未計測のままとする。依存関係を推測せず、線は稼働セッションの所属を表す。

ブロックを選ぶとミクロ表示で同じプロジェクトのセッションごとの工程・計画・チャットを確認する。受付依頼に対応するセッションは元の依頼 ID を使い、Gen5 の最新報告と判断カードと会話を同じ画面に表示する。Actio のタスク一覧は小さい一行のタイトルで、開くと正式な題名を読める。

### 放置・通信中断からの復帰 (draft)

Actio `actio:03f95a5b-2f41-4953-8364-a367701b84e9`。UX-CC-W5 / UX-CC-S6。タブを放置してから戻った利用者は、再読み込みせず最新の管制情報を読める。ブラウザは欄ごとの前回取得値と接続状態だけを持つ。カード、タスク、セッション、スプリントの正本はそれぞれ従来のサービスが管理する。

**CC-V5-INV-09** 空欄と取得失敗を区別する。定期取得に失敗しても、最後に成功した同じ欄の値を表示して一時的な通信失敗は「再接続中」と示す。タブが可視になったとき、フォーカスが戻ったとき、オンラインに戻ったときに読み直す。古い取得の結果は新しい読み取りに反映しない。WebSocket の再接続後は読み取り API で現在の状態を照合する。操作要求の再送は行わない。

再現手順は、データが表示された `/control` を開いたままタブを隠すか端末をスリープし、その間の通信中断を挟んで復帰する。復帰時の開発者ツールで `/ws` のフレームと `/v1/control/*`、`/v1/taskflow/overview` のステータスを確認する。取得に失敗する間も既存の内容が読め、接続回復後にページを再読み込みせず新しい値に変わることを確認する。

報告された `fetch failed` の発生箇所は未特定。コード上ではブラウザ側の fetch 拒否と、Cc サーバーの Actio 読み取り失敗は別経路。後者はサーバーログに詳細を残し、一覧 API では分類済みのエラー応答を返す。WebSocket は切断イベント後のバックオフを既に持つが、ブラウザの復帰時に接続の鮮度を確認しなかった。管制の定期取得にも復帰イベントからの即時取得がなかった。Web Push の Service Worker に fetch ハンドラは無い。認証失効の関与は実機未確認。

> 所属ドメイン: [`control-cards`](../domains/control-cards.domain.json) (session-coordination の下位)。設計の正本は [Cc v5 計画](../plan/2026-11-24-control-session-to-dots.md)。Actio `5075ba3e-56f7-4f53-a732-af3fda910879`。

2026-11-24 neco 指示 (原文):「人間のアクション、人間の判断が必要なものをカードにして管制が管理するようにCcを改修するので、カードの捌きやリマインドを担当して欲しい。というのをdotsに伝えたのでCcを改修する」「カードやタスク状況、スプリント状況の管理はWebWIでやり、各セッションの細かい指示はDiscordでやる」。

## 価値・シナリオ

- 価値: 人間が「いま自分がやること・決めること」を 1 か所で見て片付けられる (UX-CC-W2 / W4)。
- シナリオ V5-S2: 人間が Web の `/control` でカード・Actio タスク・動いているセッション・スプリント状況を見る。dots が優先度と催促の時刻を決め、Cc が催促する。人間はカードの回答先 (既存の画面) で答え、出所が解決するとカードが閉じる。

## 業務用語と状態の所有者

| 用語 | 状態の正本 |
|---|---|
| カード | `control_cards`。出所の参照・表示内容・捌き・催促の予定を持つ。**解決の正本は出所** |
| 捌き | `control_cards` の priority / assignee / remind_at / reminder_text / card_group と `triaged_by` (`dots:<instruction id>` / `human:<actor>`) |
| 催促 | `control_card_reminders` (送信記録) |
| 人間がやること | カードの `human_action`。質問登録と human-wait が明示値を持ち、空欄は dots が補完する |
| 起動の提案 | `launch_proposals` (migration 188・190)。種類・本体・状態・選んだ工程・司令塔・実行先を持つ。提案のカード (`owner-task` / `kaizen-proposal` / `agent-proposal`) の解決の正本 |
| 実装カード | 起動の提案を投影したカード。持ち主がカードの上で工程を選んで「実行」「見送る」する (下の「実装カードと朝の確認」) |

### 人間がやることとプロジェクト内のカード

Actio `actio:b5983f59-aa62-468e-abfa-9fb89ef91782`。V5-S2 (UX-CC-W2 / W4) で同時に複数プロジェクトを扱うとき、ミクロ表示ではプロジェクト名の一致または所属セッション ID の一致で、開いている関連カードを表示する。下段の全体カード欄では全プロジェクトを確認できる。

カードの冒頭に人間が実行・判断する一文を表示する。要旨は「詳細」で開く。一文が未設定なら種別に応じて行動の確認または判断の確認を案内する。

`POST /v1/sessions/:id/human-wait` と `POST /v1/sessions/:id/pending-question` は任意の `human_action` を受け付ける。一文は80文字以内で、表示前に空白を整え、秘密を伏字にしてメンションを無効化する。

**CC-V5-INV-09**　dots は `human_action` が空欄の開いているカードだけを補完する。反映時にも空欄を照合し、明示値を保持する。出所から明示値を読めるようになった場合はそちらを優先する。従来のカードは空欄から始まり、通常の同期と指令で補完できる。

出所 (`source_kind`) と閉じる条件は [計画の表](../plan/2026-11-24-control-session-to-dots.md#カードの出所-既存の正本を変えない) のとおり。読み方は承認インボックスの read model (`src/inbox/read-model.ts`) と human-wait / CDGD の `waiting_human` / 進捗ボードの `unresponsive`。人間依頼 (`human-command`) は AI の発言のマーカーからカードを作り、カードが解決状態の正本になる (人間の「済み」・人間依頼の OK ボタン・セッション終了で閉じる)。

日次カイゼンの提案 (`kaizen-proposal`) はセッションを持たない `human_judgment` カードとする。
提案の出所キーで 1 件にまとめる。2026-12-19 の改訂 (段 2・4) から、カイゼンの修正案は起動の提案 (`launch_proposals` の `kaizen-fix`) を正本に持ち、提案が `pending` を抜けたらカードを閉じる。提案の行を持たない従来のカイゼンのカードだけは、今までどおりカードが解決状態を持ち、人間が「済み」で閉じる。提案のカードは dots の捌きと個別の催促に載せない (段 5、CC-UL-INV-09)。

## 不変条件

| ID | 内容 | 実装 |
|---|---|---|
| CC-V5-INV-02 | カードは出所の解決状態を書き換えない。回答・実行は既存の経路へ。カードから閉じられるのは人間依頼と、提案の行を持たない従来の日次カイゼンのカード (他は 409 `resolve_at_source`)。提案のカードは起動の提案の状態で閉じる | `card-domain.ts` / `service.ts` / `card-sync-policy.ts` |
| CC-V5-INV-03 | 閉じるのは出所を読めて、未解決として現れなかったときだけ。読めなかった出所のカードは開いたまま | `card-sync-policy.ts` / `sources.ts` |
| CC-V5-INV-04 | dots は捌きの 5 列を変更し、CC-V5-INV-09 に従い空欄を補完できる。不明・閉じたカード・重複・範囲外の値は捨てる。最後に積んだ自分の指令の `done` だけを適用する。提案のカード 3 種は指令に載せず、回答に入っていても捨てる (段 5、CC-UL-INV-09) | `card-triage-policy.ts` / `card-triage-dispatch.ts` |
| CC-V5-INV-05 | 催促は Cc が出す。同じカードは最短 30 分あけ、深夜帯 (`src/shared/quiet-hours.ts`) は出さない。メンションは構造化した担当者 1 人だけ、本文の mention は無効化。提案のカード 3 種には個別の催促を出さず、朝のまとめで知らせる (段 5) | `reminder-policy.ts` / `reminder-runner.ts` / `src/discord/desk.ts` |
| CC-V5-INV-06 | API と画面は loopback / 既存の Web SSO の範囲。dots には開けない | `src/api/control-cards.ts` |
| CC-V5-INV-07 | Web と Discord は同じ use case (`ControlCardsService`) を呼ぶ | `service.ts` |
| CC-V5-INV-08 | 破棄 (`discarded`) したカードは再び開かず、捌き・催促・既定の一覧に載せず、学習・判断カードの材料へ渡さない | `card-discard-policy.ts` / `card-sync.ts` / `repository.ts` |

## 実装カードと朝の確認 (2026-12-19)

設計の正本は [無人起動の定義と本人の券](../plan/2026-12-19-unattended-launch-and-owner-ticket.md) の「朝のカード」「実装カード」。起点と券の規則は [個人契約での起動の起点と本人の証拠](personal-contract-auto-stop.md) (不変条件 CC-UL-INV-01〜20 と実装の対応もそこに置く)。2026-12-19 neco 指示 (原文)「カイゼンとdots判断はカードにして毎朝確認する感じで」「実装カードで設計/実装/反証ありかどうかを選んで実行できるようにしよう」。

### 提案のカード

起動の提案 (`launch_proposals`) を正本とし、カードは出所を参照する投影のまま (CC-V5-INV-02)。

| 提案の種類 | カードの出所 | 出どころ | 実行の前の状態 | 実行で作る券 |
|---|---|---|---|---|
| `owner-task` | `owner-task` | 持ち主が登録した実装のタスク。今の登録口は本人のウィジェット (`POST /v1/owner-entry/tasks`・`/instructions`) と本人のリモート MCP (`POST /v1/remote-owner-entry/instructions`)。WebUI からタスクを登録する口はまだ無い | 有人・本人 | カードから実行すると `web-instruction`。ウィジェット・本人のリモート MCP から指示と一緒に実行したときは `widget-instruction` / `remote-instruction` |
| `kaizen-fix` | `kaizen-proposal` | 日次カイゼン・依存関係点検の修正案 (段 4) | 無人 | `card-approval` |
| `agent-request` | `agent-proposal` | 指令ブリッジから来た出し手 (dots・Duet・Muse・Grok・Gemini の Agent) の依頼 (段 4) | 無人 | `card-approval` |

- 提案の状態: `pending` → `approved` → `launched` / `launch_failed`、または `dismissed` (見送り) / `expired` (期限切れ)。拠点を実行先に選んだ提案は本社の側で `site_pending` (拠点で承認待ち。段 8)。
- 同一性は出所のキーで 1 件 (カイゼンは `kaizen-<run>-<n>`、出し手の依頼は `agent-request:<request_id の SHA-256>`、拠点で受けた提案は `hq-proposal:<本社の提案 ID>`)。
- 提案のカードは、提案の状態が `pending` を抜けたら同期で閉じる (`card-sync-policy.ts` の `resolvedKeys`)。カードの「済み」では閉じない (`markDone` は 409 `resolve_at_source`)。
- `pending` のまま 7 日たった提案は `expired` にする (設定 `launch_proposals.expire_days`、1〜90 日)。

### 実行と見送り

- 口 (loopback、管理トークン): `GET /v1/launch-proposals`、`GET /v1/launch-proposals/targets` (実行先の選択肢)、`POST /v1/launch-proposals/:id/run` (`{stages, commander, note?, target?}`)、`POST /v1/launch-proposals/:id/dismiss`。管理トークンの無い要求 (指令ブリッジの鍵・セッション・リモート / ウィジェットのトークンだけの要求を含む) は実行も見送りもできない (CC-UL-INV-08)。
- 工程 (`stages`): `design` / `implement` / `refute` を個別に入れる・入れない。1 つも選ばない実行と未知の工程名は 400 (既定は 3 つとも)。司令塔 (`commander`): `claude` / `neon`。実行先 (`target`): `hq-pc` (既定) か、接続中で持ち主が一致する拠点 `site:<id>`。使えない実行先は 409 で断り、黙って別の実行先に切り替えない。事業者のクラウドは選べない。
- 実行の処理: 工程を保存する → 提案を承認済みにし、同じトランザクションで券を作って使用済みにする → 既存の起動の経路で司令塔を起動する (起点 `self`、metadata に券の ID と提案の ID)。2 回押しても起動は 1 回で、2 回目は最初の結果を返す。起動に失敗したら `launch_failed` にして理由をカードに出し、`pending` に戻さない。
- 司令塔への依頼文は、選んだ工程から決まった文面で組み立てる (`src/launch-proposals/commander-prompt.ts`、LLM に書かせない)。入れない工程は「やらない」と明記する。反証は実装したセッションとは別のセッションが行い、dots と Astra には任せない。反証ありなら実装へ差し戻し、差し戻しは 2 回まで、超えたら人間の判断のカードにする。工程ごとの進み具合は既存の[プランと進捗](control-session.md)に載せ、工程のための新しい状態は持たない。
- 承認の画面には依頼の本文を出し、持ち主が読んでから決められるようにする (券で分かるのは誰がいつどの証拠で承認したかまでで、文面を誰が書いたかは分からない)。

### 朝の確認 (段 5)

段 5 は作業ブランチ `feat/morning-digest` (Revisor の local PR、審査中) で実装した。

- 決まった時刻 (設定 `launch_proposals.morning_digest_hour`、既定 8 時) 以降に 1 日 1 回、期限切れを反映したうえで `pending` の提案を種類ごとに 1 通にまとめて管制チャンネルへ出す。0 件と深夜帯 (`src/shared/quiet-hours.ts`) は出さない。送れたときだけ当日の日付を保存し、再起動をまたいでも同じ日に 2 回出さない。本文のメンションと秘密は無害化する。
- 提案のカード 3 種 (`PROPOSAL_CARD_SOURCES`) は、24 時間ごとの個別の催促と dots の捌き (`card_triage`) から外す (CC-UL-INV-09)。ほかのカードの捌きは dots のまま。
- Web の `/control` の実装カードの欄に「朝の確認」(`pending` の提案を種類ごとに並べる) と「起動失敗」を置く。

## 破棄 (実装メモ 14)

2026-11-24 neco 指示 (原文)「すでに終了したセッション(現状管制が持つアクティブでないセッション)の判断カードは捨ててよい」「状態にdiscardを用意して学習にも使わないようにする。」。

- カードの状態は `open` / `closed` / `discarded`。破棄は `discarded_at` / `discard_reason` を残す。
- 判断カード (`human_judgment`) は持ち主のセッションが active (`sessions.status = 'active'`) のときだけ開いたまま置く。`session_id` があればそのセッション、無い `confirm-pending` は PR を出した Cc セッション (`confirm_runs` → `pr_records.author_session_id`) で判定する。理由は `session_inactive` (持ち主が active でない) / `session_unresolved` (持ち主を引けない)。
- 破棄しない: セッションに属さない判断 (`management-waiting-human` / `director-blocked` / `github-issue-approval`)、`session_id` の無いその他の判断カード、`human_action` (`human-command` / `session-unresponsive`)。持ち主の判定に要る読み取りが失敗した巡回も破棄しない。
- 破棄は出所を書き換えない (CC-V5-INV-02)。同期で作るときに持ち主が active でなければ最初から `discarded` で作り、出所が開いたままでも開き直さない。依頼窓口のスレッドへ知らせない。
- 学習: Cc には `control_cards` の内容を Genius など学習・判断カードの材料へ渡す経路が無い (2026-11-24 時点)。作るときは `discarded` を除く (CC-V5-INV-08)。

## 構成

- 巡回 (1 分、`session.control_session_enabled` が ON の間): 出所の同期 → dots への `card_triage` 指令 → 催促。
- 既定の捌き: 作成時に優先度 normal・催促は 24 時間後。催促した後も 24 時間後に次の予定。提案のカード 3 種は催促しない (段 5)。
- dots への指令 ([指令ブリッジ](agent-instructions-bridge.md)) は開いているカード (提案のカード 3 種を除く。段 5) の集合、捌き、表示用の一文の変更を検知し、最短 10 分あけて 1 件だけ積む。前の指令が終わっていなければ積まない。params は一文の空欄を先に取り、各グループを優先度・古い順に並べて最大 20 件、要旨 200 字、8000 バイト以内。回答 `detail.cards[]` は `{card_id, priority, assignee?, remind_at?, reminder_text?, group?, human_action?}`。設定 `control_cards.dots_triage_enabled` は既定 ON。
- 催促の届け先: 依頼窓口のスレッド (依頼から起動したセッションのカード)、無ければ管制チャンネル (メンションなし)。
- API: `GET /v1/control/cards?state=open|closed|all|discarded` (既定 open。`all` は開閉だけで、破棄は `discarded` でだけ読める。応答に `discarded_count`)、`PATCH /v1/control/cards/:id` (捌き 5 列と人間依頼の `done`)、`GET /v1/control/sprints` (スプリントの投影、読み取り専用で Actio へ書かない)。
- C++ 版だけ: 1 件ごとに `answer` (見ている人が答えられるかと、その形) が付く。決まりは [declarative-ui](declarative-ui.md#5-カードに答えられるか)。
- Web `/control`: カード (捌きの編集)・Actio タスク (既存 taskflow 一覧)・動いているセッション ([プランと進捗](control-session.md))・スプリント状況の 4 欄に、実装カード (朝の確認を含む) と端末の鍵の欄を足した。カードの管理面は Discord に作らない。

## 復旧

- migration 161 は既存行を保持し、一文の列を空欄で追加する。Actio 依頼の migration 162 を適用済みの DB でも、台帳にない 161 を次の移行で適用する。両方を含むスキーマの版は 162。
- Actio の部分取得は取得済みの範囲と失敗を表示する。管制カードは再接続中も直前の一覧を表示し、プロジェクトのミクロ表示では関連カードに絞る。破棄済み一覧の自動取得は、その一覧を開いている間だけ行う。
- Revisor #4220 の統合は Actio `actio:007240b4-4497-455c-b371-04dee169bedc` を参照。
- `control_cards` を空にしても次の巡回で開いているものが作り直される (捌きと催促の記録は失う)。
- `control_cards.dots_triage_enabled` を OFF で指令を出さない (既定の捌きで回る)。
- 管制を OFF (`session.control_session_enabled`) でカードの巡回は止まる。カードの表は残る。

## 実装の対応

`src/control-cards/` — `card-domain.ts` (用語)、`card-sync-policy.ts` / `card-discard-policy.ts` / `card-triage-policy.ts` / `reminder-policy.ts` (業務判断)、`card-sync.ts` / `human-command-cards.ts` / `card-triage-dispatch.ts` / `reminder-runner.ts` / `service.ts` (use case)、`repository.ts` / `sources.ts` / `card-owner-sessions.ts` (adapter)、`runtime.ts` (組み立て)。`src/api/control-cards.ts`、結線 `src/bootstrap/v5-desk-cards.ts`。

起動の提案と実装カード: `src/launch-proposals/` — `proposal-domain.ts` (用語・工程と状態の判定・券の種類)、`commander-prompt.ts` (司令塔への依頼文)、`site-target-policy.ts` (拠点を実行先にするときの判定)、`service.ts` (use case)、`launch-port.ts` (券と起動を呼ぶ 1 つの口 `ProposalLaunchPort`)、`owner-ticket-launch-adapter.ts` (口の実装)、`repository.ts` (保存)。段 5 は `morning-digest-policy.ts` (朝のまとめの判定と文面)・`morning-digest-runner.ts` (定期実行)。`src/api/launch-proposals.ts`、カードの出所は `src/control-cards/sources.ts`、migration は `src/db/launch-proposals-migration.ts` (188)・`launch-proposals-site-target-migration.ts` (190)。

Web (`/control`):

- `web/src/pages/Control.tsx` — 4 欄の配置。
- `web/src/pages/control/CardsPanel.tsx` — カード欄と捌きの編集 (`CardEditor`、「破棄済み n 件」の切替、経過時間 `elapsed`・催促時刻の入力 `toLocalInput`)。人間依頼だけ「済み」を出す。
- `web/src/pages/control/SessionsPanel.tsx` と `SessionProgress.tsx` — 動いているセッションとプラン・進捗 ([control-session.md §13](control-session.md))。未計測・取得できないを出し分ける。
- `web/src/pages/control/TasksPanel.tsx` — Actio タスク (既存 taskflow 一覧を読むだけ)。
- `web/src/pages/control/SprintsPanel.tsx` — スプリント状況 (投影を読むだけ)。
- `web/src/pages/control/controlApi.ts` — 画面が呼ぶ API (`call`・`ApiError`・`controlApi`・過去の雑務の `choresApi`)。
- `web/src/pages/control/usePolling.ts` — 一定間隔の読み直し。読めなかった回は前の値を残してその欄だけ失敗を出す。
- `web/src/pages/control/LaunchProposalsPanel.tsx` — 実装カードの欄 (依頼の本文・工程 3 つ・司令塔・実行先・追加の指示・「実行」「見送る」、拠点で承認待ち)。
- `web/src/pages/control/MorningCheckSection.tsx` — 朝の確認 (段 5、`feat/morning-digest`)。
- `web/src/pages/control/OwnerDeviceKeysPanel.tsx` — 本人のウィジェットの端末の鍵の発行と失効 ([cost-observability.md の SPEC-COST-WIDGET-BRIDGE](cost-observability.md#SPEC-COST-WIDGET-BRIDGE))。

## テスト

`src/control-cards/policies.test.ts` (同期の開閉・読めない出所・dots 回答の範囲外・催促の間隔と深夜帯・破棄の判定)、`use-cases.test.ts`、`src/api/control-cards.test.ts`、`web/src/pages/Control.test.tsx`。

実装カードと朝の確認: `src/control-cards/launch-proposals-cards.test.ts` (提案のカードの開閉と従来のカイゼンのカード)、`src/launch-proposals/service.test.ts`・`proposal-domain.test.ts`・`commander-prompt.test.ts`、`src/api/launch-proposals.test.ts`、`web/src/pages/control/LaunchProposalsPanel.test.tsx`。段 5 は `src/launch-proposals/morning-digest.test.ts`、`policies.test.ts`・`use-cases.test.ts` (提案のカードを捌きと催促から外す)、`web/src/pages/control/MorningCheckSection.test.tsx`。
