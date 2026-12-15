---
id: CC-GEN5-DRIVE
domain: gen5-flow
status: draft
---

# Gen5 ループの送り手 (段階・周回・振り分け・中継・再試遊)

Gen5 の 8 ステップ ([状態の読み取り](gen5-flow-status.md)、CC-GEN5-STATUS) を、Cc が自分で回す側の仕様。
人の作業は待たない。人が埋めた所 (`origin = human` の記録) は変更列に積まれた事実として段階を進めるだけで、
ループはそれを待たずに 8 から 1 へ戻って周回し続ける。

関連: UX-CC-W5 (外部サービスが中断しても安全に続けられる)、CC-INV-04 (未確認を成功・完了へ変換しない)、
CC-MGMT-02 (変更列)、CC-MERGE-RETURN (再試遊の受付台帳)、T9a (personal-contract-auto-stop.md)、
T3 (separate-account-one-shot.md)、GUH-SPEC (glab-unity-hub.md §4d)。Gen5 専用の UX 価値 ID は未採番 (draft、LLM 作成)。
Officina はこの流れの対象外 (参照しない)。

## 用語

| 用語 | 意味 |
|---|---|
| 段階の記録 | `cc:gen5-stage`。直前の段階と違うステップのシグナルが入ったときに積む。summary は `<前>→<後>` (前が無ければ `なし`) |
| 周回の記録 | `cc:gen5-cycle`。summary は `周回 <n> を開始 (<前>→1)` |
| 送り手 | Cc が自分で起こす振り分け・中継・タスク作成・再試遊の起動 (契約 C2) |
| ジョブ | 送り手の永続の仕事 (`gen5_jobs`、migration 185、`implement` は 186)。キーは元の出来事から決まる |

## 運用モード (CC-GEN5-DRIVE-00)

env `CONCORDIA_GEN5_MODE` (`solo` | `org`、既定 `org`、それ以外は起動を止める) で 2 つの経路を切り替える。実装は `src/gen5-flow/domain/mode.ts`。
決定: neco 2026-12-13「API の経路は残す。ソロモード (個人プロダクト) と組織モード (API キー・T9a・トークン前提) を作り、設定で切り替える。今回はソロで動かす」。

| | ソロモード `solo` (個人プロダクト) | 組織モード `org` |
|---|---|---|
| Calliope | T9a に個人プロダクト `gen5-calliope` を名乗り、個人ログインの `claude -p` (API を使わない) | 名乗らない。別アカウント (T3) のキーがあれば `runAvailableText`、無ければ T9a が断る (保留・再試行) |
| Conflux | `CONFLUX_HOOK_TOKEN` が無ければ `CONFLUX_URL` か既定の `http://127.0.0.1:4350` へトークン無しで送る (loopback に限る)。Conflux も `CONFLUX_MODE=solo` | `CONFLUX_URL` と `CONFLUX_HOOK_TOKEN` が必須。無ければ起動を止める |
| Discutere (感想の受け口、Ingenium から) | `DISCUTERE_MODE=solo`: loopback のトークン無し要求を受ける。Ingenium の post-config は `stack.mode: "solo"` | `DISCUTERE_PERSONA_BRIDGE_TOKEN` 必須 (Ingenium は `stack.discutere.token`) |

- モードは Gen5 が有効 (`CONCORDIA_GEN5_PROJECTS` が空でない) なときだけ効く。組織モードで Conflux の宛先が無くても、Gen5 が無効なら起動は止めない。
- 4 つのサービスのモードは揃える (Concordia `CONCORDIA_GEN5_MODE`、Conflux `CONFLUX_MODE`、Discutere `DISCUTERE_MODE`、Ingenium の `stack.mode`)。

## 対象プロジェクトの設定 (CC-GEN5-DRIVE-01)

env `CONCORDIA_GEN5_PROJECTS` (JSON)。キーは Cc の登録プロジェクトコード。未設定・空ならどのプロジェクトも無効で、
購読もジョブも作らない (他のプロジェクトに影響しない)。値が壊れていれば起動を止める (黙って無効にしない)。
検査は `src/gen5-flow/domain/project-config.ts` (zod)。

| 項目 | 必須 | 意味 |
|---|---|---|
| `conflux_project` | ○ | Conflux のプロジェクトコード |
| `praeforma_project` | ○ | Praeforma のプロジェクト ID (仕様の同期先) |
| `ux_sources` | | UX 基準のファイル・ディレクトリ (登録の本体 checkout からの相対、または絶対)。ディレクトリは直下の `.md` を名前順に最大 12 件 |
| `actio_assignee` | | Actio のタスクの担当者 ID。null なら binding の既定 (loopback のチームなら owner) |
| `replay` | | マージ後の再試遊の起動 `{command, args[], cwd(絶対), timeout_minutes(既定 120)}` |

Conflux の宛先 (`gen5ConfluxTarget`): `CONFLUX_URL` と `CONFLUX_HOOK_TOKEN` が揃っていればそれを使う。組織モードでトークンが無ければ起動を止める。ソロモードでトークンが無ければ **個人運用**
(neco 2026-12-13「今は他人の意見が入る経路がないので Discutere と Conflux も個人のプロダクトとして扱う」) として、`CONFLUX_URL`
(無ければ既定の `http://127.0.0.1:4350`) へ Authorization 無しで送る。Conflux はソロモード (`CONFLUX_MODE=solo`) でトークン未設定なら loopback のトークン無し要求だけを受ける
(Conflux spec/architecture/cc-integration.md「認証」)。トークン無しの宛先は loopback の http に限り、外を指していれば起動を止める。
送信元の綴りは既存の規則 (CC-GEN5-STATUS-03、`resolvePlaytestProjectCode`) で登録コードへ寄せる。新しい正規化は足さない。

ICE の例:

```json
{"ICE":{"conflux_project":"ICE","praeforma_project":"01M4TQ22SZKTZ6M1NZ7W706PM1","ux_sources":["Docs/Spec"],"actio_assignee":null,
 "replay":{"command":"node","args":["Tools/autoplay-run.mjs","--json"],"cwd":"D:/MELPOT/ICEUnityProjects","timeout_minutes":120}}}
```

## 段階の切り替わりと周回 (CC-GEN5-DRIVE-02)

- 変更列に記録が入るたび (外部の ingest、Ingenium の試遊感想の内部記録、Cc 自身の記録)、また受付台帳に記録が入るたびに、
  対象が Gen5 有効プロジェクトなら、そのシグナルのステップを求める (`stepOfSignal`)。2 つのステップにあるシグナルは後のステップ。
- 直前に積んだ `cc:gen5-stage` の後のステップと違えば、`cc:gen5-stage` (origin system) を積む。
- 次が 1 で、まだ周回が無い (初回) か前が 7 以上なら、`cc:gen5-cycle` を積み周回番号を +1 (初回は 1)。2〜6 から 1 へ戻っても数えない。
- 周回番号は最新の `cc:gen5-cycle` の summary から読む。別表は作らない。
- event_key は元の出来事から決まる (`cc:gen5-stage:<元のキーの digest>`)。同じ元の出来事を 2 度観測しても二重に積まない・数えない。
  周回を段階より先に積む (段階の記録が処理済みの印なので、間で止まっても次の観測で数え直せ、キーが同じなので二重にならない)。
- `cc:gen5-stage` と `cc:gen5-cycle` はどのステップのシグナルでもない (状態の判定で無視する)。
- 判定は純関数 `src/gen5-flow/domain/cycle.ts`、積むのは `application/stage-tracker.ts`。観測は 1 本の列で順に処理する。
- 依頼の経過の記録 (`appendLifecycle`、`cc:request_*`) はステップのシグナルではないので購読に流さない。

## 永続ジョブ (CC-GEN5-DRIVE-03)

- 表 `gen5_jobs` (migration 185、186 で `implement` を追加): `key` (主キー、`<kind>:<元のキーの digest>`)、`kind` (`proposal` / `adoption` / `implement` / `replay`)、
  `state` (`pending` / `running` / `done` / `failed`)、`attempts`、`next_attempt_at`、`payload` (途中の結果)、`last_error`。
- 走らせ手 (`application/job-runner.ts`) は 2 本の列で回す: 振り分け・中継・Actio・実装の起動と、再試遊 (同時 1 本)。5 秒ごと、積んだときにも起こす。
- 取り出しは `pending → running` の条件付き更新。起動時に前のプロセスが `running` で残したものは `pending` に戻し attempts を 1 足す。
- 設定から外したプロジェクトのジョブは走らせずに `failed` で閉じる。

## 改善提案の振り分けと中継 — 契約 C2 (CC-GEN5-DRIVE-04/05)

`di:improvement_proposal` (Discutere、origin ai) を受けたら、Gen5 有効プロジェクトなら `cc:gen5-proposal` を積み、
`proposal` ジョブを作る。人の承認は待たない。ジョブは次の段を順に進め、各段の結果を payload に残す (再試行では済んだ段を飛ばす)。

| 段 | Calliope のスキル | 外への書き込み | 記録 |
|---|---|---|---|
| 1 振り分け | `po-triage` | — | `cc:gen5-triage` (origin ai、route なら潮流と UX 根拠、drop なら理由) |
| 2 閉じる | `tide-close` | Conflux `POST /api/projects/:code/tides/:slug/close` `{reason, origin:"ai", closedBy:"concordia"}` | `cc:gen5-tide-closed` (理由つき) / `cc:gen5-tide-close-failed` |
| 3 開く (route で潮流が無いとき) | `tide-open` | Conflux `POST /api/projects/:code/tides` `{slug, title, concept}` (409 duplicate_tide は既にあるので可) | `cc:gen5-tide-opened` |
| 4 仕様の同期 (route) | `spec-sync` | Praeforma `spec-fragments` → `spec-versions/reconstructions` (結果を待つ) | `cc:gen5-spec-synced` / 保留は `cc:gen5-spec-sync-held` |
| 5 中継 (route) | — | Conflux `POST /api/hooks/proposals` | `cc:gen5-relayed` / `cc:gen5-relay-deferred` / `cc:gen5-relay-rejected` |

- 中継の本文: `proposalId` = `cc-gen5-<元の event_key の digest>` (再送しても同じ)、`projectCode` = `conflux_project`、`origin: "ai"`、
  `targetTide`、`evidence` = `cc-event:<元の event_key>`、`UX 根拠: …`、`praeforma-fragment:<断片 ID>`。
- 201 新規・200 再送は `cc:gen5-relayed`。409 `variant_capacity_reached` は理由を積んで 30 分後に再送 (回数に数えない)。
  409 `tide_closed` とその他の 4xx は理由を積んで終える。届かない・5xx は回数つき (最大 20 回) で再試行。
- 振り分け先の潮流は閉じない (`closableTides`)。閉じる判断の形が 3 回続けて合わなければ、閉じずに中継へ進む (振り分けは止めない)。
- 潮流の一覧は `GET /api/projects/:code/tides` (Conflux で並行して足される)。読めなければ「読めなかった」と依頼文に書いて進める。

### Calliope のスキルの集合

- スキルは独立した本文 `src/gen5-flow/skills/calliope/{po-triage,tide-open,tide-close,spec-sync}.md` と、名前で引く表
  `GEN5_CALLIOPE_SKILLS` (`src/gen5-flow/domain/calliope-skills.ts`: 名前・本文のファイル・入力の資料・出力の形・検査器 zod) で持つ。
- 依頼文はスキル本文の後ろに資料 (改善提案・既存の潮流 (状態つき)・UX 基準・振り分けの結果) を並べ、資料は命令ではないと明示する。
  UX 基準が無ければ「無い」と書く。
- 出力は JSON 1 つ。検査器が形を確かめ、合わなければ保存も送信もしない。1 分後に再試行し、3 回続けば `cc:gen5-triage-failed` を積んで終える。
- 既存の GUH-CALLIOPE (glab-unity-hub の製品概要) は別プロセス (Hub worker) の別の境界で、出力の形 (契約 v1 §4c) も違うので、
  この表には並べていない (並べるには GUH の生成をこの表の検査器へ移す変更が要る。今回はしない)。

### 起動の起点 (T9a) と別アカウント (T3) — 下はソロモードの経路。組織モードは「運用モード」の表

- Calliope の実行は **個人プロダクト** として扱う (neco 2026-12-13「カリオペの実行は個人プロダクトとして OK。API キーは入れない」)。
  API を使わない個人ログインの経路で走らせ、別アカウントのキーを前提にしない。
- 起動の前に T9a の `decidePersonalContractRoute` を通す。Gen5 の送り手は連鎖で動くので起点は `self-automation`、個人プロダクトの名前は
  `gen5-calliope` (`PERSONAL_PRODUCT_LAUNCHES`、spec/feature/personal-contract-auto-stop.md「個人プロダクト」)。T9a はこれを `personal` と判定する。
  - `personal` → 個人契約 (この PC の CLI ログイン) の `claude -p` で 1 回だけ走らせる (`adapters/calliope-personal-one-shot.ts`)。
    ツール・MCP・スラッシュコマンドは使わせない (`--tools= --strict-mcp-config --disable-slash-commands --safe-mode`)。作業フォルダは
    ワークスペースの外 (`%LOCALAPPDATA%/Concordia/gen5-calliope-home`、CLAUDE.md を読ませない)。親の `ANTHROPIC_API_KEY` /
    `ANTHROPIC_AUTH_TOKEN` / `CONCORDIA_HOOK` は子に渡さない (API ではなく CLI のログインで動かす)。プロンプトは stdin、3 分で打ち切る。
  - `separate-account` → T3 の `runAvailableText` で走らせる (個人プロダクトの一覧から外したときだけ起きる)。
  - `refused` → 起動せず、ジョブを保留 (30 分後に再試行、回数に数えない) にして、理由を `cc:gen5-triage` (origin system) に積む。
- 個人ログインで動かすので、CLI のログインが切れていれば失敗 (`unavailable`) になり、ジョブの再試行に乗る。
- 対話セッション・委託の別アカウント起動 (`SEPARATE_ACCOUNT_SESSION_ROUTE_WIRED`) は使わない (セッションを起動しないため)。

### 仕様の同期 (Praeforma)

- 仕様の修正は議論の後 (ステップ 3→4) のループの中で同期的に行う。非同期のキューには積まない。
- route のとき `spec-sync` の変更案を、GUH-SPEC と同じ Praeforma の口 (`PraeformaSpecClient`、書き込みはローカルモードの Origin 規則に合わせて
  loopback origin を付ける `LoopbackServiceHttp`) で送る: 断片 `POST /api/projects/:pid/spec-fragments` `{content, sourceEventId}`
  (sourceEventId は proposalId と同じ。同じ値は Praeforma が replay として扱う) → 再構築案 `POST …/spec-versions/reconstructions` (最大 5 分待つ)。
- 両方済んだら `cc:gen5-spec-synced` を積んで中継へ進む。どちらかが失敗・未応答なら中継せずにジョブを保留 (10 分後に同じジョブの中で再試行) にし、
  理由を `cc:gen5-spec-sync-held` に積む。再構築案の採否 (decide) は人の判断なので待たない。

## 採用から Actio のタスク (CC-GEN5-DRIVE-05)

- `cf:adoption` (人の採用でもよい) を受けたら `adoption` ジョブを作る。Actio の既存の binding (`createActioBindingReader`) を
  `selectGen5ActioBinding` (CC-GEN5-STATUS-05 と同じ規則) で 1 つに決め、`POST /api/tasks` (`source: "concordia.gen5.v1"`、
  `sourceRef: gen5-adoption-<digest>`、executorType ai) で作り、`cc:gen5-actio-task` を積む。
- binding が無い・決まらない・4xx は `cc:gen5-actio-task-failed` に理由を積んで終える (止まらない)。届かないときは最大 10 回再試行。

## Actio のタスクを Cc が実装させる (CC-GEN5-DRIVE-09)

指示書 D21 (Cc が各サービスの緩衝材で、自動化の主体。サービス同士は直接受け渡さない) と D28 (ステップ 5〜7 の受け渡しを Cc 経由にする) による。
決定: neco 2026-12-13「Actio に登録されたタスクを Cc がなおす」。

- `cc:gen5-actio-task` (CC-GEN5-DRIVE-05 で Cc が積んだもの) を観測したら `implement` ジョブを作る (キーは元の記録から決まる。同じ記録で 2 つ作らない)。
- ジョブは元の記録の summary から Actio のタスク ID を読み、作業ブランチ `gen5/implement-<digest 12 桁>` を決め、
  プロジェクトの本体 checkout (`repo_path`) からローカル main 起点の作業ツリーを作って Cc のセッションを起こす (`spawnSession`、起点 `self-automation`、
  委託の保留記録 `callName: "gen5-implement"` で起動時の依頼文を渡す)。起こせたら `cc:gen5-implement-started` (ステップ 7) を積む。
- 依頼文はセッションに「ローカル PR は Cc の手順で Revisor へ出す (Revisor の CLI で直接出さない)」と伝える。Cc を通った提出は
  CC-GEN5-DRIVE-06 の `cc:gen5-review-started` になり、審査の終局通知 (`cc:gen5-review-verdict`) は同じセッションへ届くので、不可ならセッションが直す。
- 起動は T9a を通す。名乗り (`personalProduct`) は運用モードで決まる: ソロは `gen5-implement`、組織は無し。
  `gen5-implement` は `PERSONAL_PRODUCT_LAUNCHES` に載っている (neco 2026-12-14) ので、ソロモードは個人ログインのセッションで起こす。
  組織モードは別アカウントの対話セッションの経路 (`SEPARATE_ACCOUNT_SESSION_ROUTE_WIRED`) が配線されるまで T9a が断り、
  理由を `cc:gen5-implement-refused` に積んで終える (個人ログインへ落とさない。ループは止めない。再試行しない)。
  T9a の判定は作業ツリーを作る前に行う (断られる起動のために作業ツリーを残さない)。
- 本体 checkout が登録に無い・作業ツリーを作れない (同名のブランチがあるなど) は `cc:gen5-implement-failed` に理由を積んで終える。
  費用の停止中・セッションの起動失敗は最大 5 回再試行し、尽きたら `cc:gen5-implement-failed` を積む。
- 例外 (D28): Actio が自分でタスクを引いて実装する経路 (自律スプリント・dots の claim) は Cc を通さないまま残す。Cc が作るタスクには
  スプリントを付けないので、自律スプリントには載らない (同じタスクを 2 か所で実装しない)。自律スプリントの開始前の遮断器の確認は
  `POST /v1/autonomous-loop/circuit-breaker/check` に `{ "source": "actio_sprint" }` だけを送る状態確認として受け付ける (CC-MGMT-09)。

## 審査中 (7) とマージ後 (8) の区別 (CC-GEN5-DRIVE-06)

- Revisor へローカル PR を提出した (`submitSessionLocalPr` の `onReviewSubmitted`、提出・再提出で PR が open のとき) とき、
  提出先のリポジトリが Gen5 有効プロジェクトなら `cc:gen5-review-started` (ステップ 7) を積む。
- Revisor の終局通知 (`session.inject`、source `revisor`、`revisorTerminalKind` が merged / failed / action_required と判定した先頭行。
  Anatomia・Augur の判定を含む) を受けたら、先頭行の `<repository>#<number>` のプロジェクトが Gen5 有効なら `cc:gen5-review-verdict` (ステップ 7) を積む。
- 受付台帳の記録は、どの status でも `merge-return:observed`、queued なら `merge-return:queued` で、どちらもステップ 8 (マージ後)。

## マージ後の再試遊 (CC-GEN5-DRIVE-07)

- 受付台帳に queued が入ったら (`MergeReturnService` の `onRecorded`、保存の確定後)、そのプロジェクトに `replay` があれば `replay` ジョブを作る
  (キーは `<プロジェクト>:<マージ SHA>`。同じマージで 2 つ作らない)。
- ジョブは argv をシェル無しで起動する (`shell: false`、cwd は設定のもの、stdin 閉じ、出力は読み捨て)。同時 1 本、`timeout_minutes` で木ごと止める。
  起動を `cc:gen5-replay-started` (ステップ 8)、終わり方を `cc:gen5-replay-finished` (シグナルではない) に積む。exit 0 以外は失敗で閉じる (再試行しない)。
- 試遊の結果は Ingenium が従来どおり `ig:playtest-review` で返し、それがステップ 1 → 周回 +1 になる。
- `CONCORDIA_MERGE_PLAYTEST_RETURN` の `agent` に `ingenium` を書ける (CC-RET-INV-08)。`ingenium` は指令ブリッジに指令を出さず、
  再試遊はこの送り手が `replay` で起動する。muse / dots のままでも `replay` があれば起動する (両方を動かしたくなければ `ingenium` にする)。

## 状態の読み取り (C1) への追加

`GET /v1/gen5/projects/:code/status` の応答に `cycle: { number, started_at } | null` を足す (最新の `cc:gen5-cycle`。
変更列を読めなければ null)。判定は純関数 `judgeGen5Cycle` (`domain/status.ts`)。

## #248 (CC-GEN5-STATUS、1557240b) からの差分

ステップの表 (`src/gen5-flow/domain/steps.ts`) と [状態の仕様](gen5-flow-status.md) の表を次のとおり変えた。判定の規則は変えていない。

| ステップ | #248 | この仕様 |
|---|---|---|
| 2 担い手 | Voluptas | Ingenium（Voluptas の一時代行） |
| 2 シグナル | `vo:playtest-judgment` ほか | 先頭に `ig:feedback-stacked` を追加 |
| 4 シグナル | `di:improvement_proposal`、`cc:gen5-proposal` | `cc:gen5-triage` を追加 |
| 5 シグナル | `cf:build`、`cf:playtest`、`cf:adoption` | `cc:gen5-relayed`、`cf:tide-closed` を追加 |
| 7 シグナル | `merge-return:observed` | `cc:gen5-implement-started`、`cc:gen5-review-started`、`cc:gen5-review-verdict` (`merge-return:observed` は 8 へ) |
| 8 シグナル | `merge-return:queued` | `merge-return:observed`、`merge-return:queued`、`cc:gen5-replay-started` |
| サービス | ingenium 1,8 / concordia 4,7 | ingenium 1,2,8 / concordia 4,7,8 |
| C1 | — | `cycle` を追加 |

## 失敗と復旧

- 送り手の失敗は運用ログ (`gen5-driver`) に残し、記録を受け付けた側 (ingest・受付台帳・提出) を失敗させない。
- 段階の記録の取りこぼし (元の記録の保存と段階の記録の間で Cc が止まった) は、次の観測では埋めない (次のシグナルで段階は進む)。
- ジョブは表にあるので再起動後も続きから回る。Actio のタスク作成は、作成と完了の記録の間で止まると再起動後にもう 1 件作りうる。
- 止めるには `CONCORDIA_GEN5_PROJECTS` から外す (購読もジョブも止まり、残ったジョブは走らせずに failed で閉じる)。表と記録は残す。

## 実装の配置

| 責務 | ファイル |
|---|---|
| 設定の検査 | `src/gen5-flow/domain/project-config.ts` |
| ステップの表・シグナル → ステップ | `src/gen5-flow/domain/steps.ts` |
| 段階と周回の判定 | `src/gen5-flow/domain/cycle.ts` |
| Calliope のスキルの表・検査器・依頼文 | `src/gen5-flow/domain/calliope-skills.ts`、本文 `src/gen5-flow/skills/calliope/*.md` |
| 決定的なキー | `src/gen5-flow/domain/driver-keys.ts` |
| Revisor の終局通知の読み取り | `src/gen5-flow/domain/review.ts` |
| 入口 (観測の振り分け) | `src/gen5-flow/application/driver.ts` |
| 段階と周回を積む | `src/gen5-flow/application/stage-tracker.ts` |
| ジョブの走らせ手・結果 | `src/gen5-flow/application/job-runner.ts`、`job-outcome.ts` |
| 振り分け〜中継 / Actio / 実装の起動 / 再試遊 | `application/proposal-job.ts`、`adoption-job.ts`、`implement-job.ts`、`replay-job.ts` |
| T9a を通した Calliope の起動 | `src/gen5-flow/application/calliope-runner.ts` |
| 口 | `src/gen5-flow/application/driver-ports.ts` |
| アダプタ | `adapters/job-store.ts`、`management-ledger.ts`、`project-directory.ts`、`conflux-client.ts`、`calliope-one-shot.ts`、`ux-sources.ts`、`praeforma-spec-sync.ts`、`actio-task-writer.ts`、`implement-launcher.ts`、`replay-launcher.ts` |
| 組み立て | `src/gen5-flow/driver-runtime.ts`、配線 `src/bootstrap/core.ts` |
| 表 | `src/db/gen5-jobs-migration.ts` (版 185)、`gen5-jobs-implement-migration.ts` (版 186)、Postgres の baseline |
| 変更列の購読と内部記録 | `src/management/service.ts` (`onEventRecorded`、`recordInternalEvent`)、`repository.ts` (`latestEventOfKind`) |
| 受付台帳の知らせ・ingenium | `src/conflux/merge-return-service.ts`、`config.ts`、`runtime.ts` |

## 確かめた事実 (2026-12-13、MELPOT PC)

- 動いている Cc の設定画面 (`GET /v1/admin/settings`) で、別アカウントのキーは Anthropic・OpenAI とも `set: false`。
  このままでは T9a が `self-automation` の Calliope の起動を断り、振り分けジョブは保留になる (中継まで進まない)。
- Praeforma (port 8889) に ICE のプロジェクト `01M4TQ22SZKTZ6M1NZ7W706PM1` がある。
- (2026-12-15) Amicii も載せた (neco「Amicii でやる」)。Cc の登録コードは `Amicii`、Conflux のワークスペースは `Ai`、Praeforma は `01M9V0HJ0GTS4900SX62CJNASQ`。
  再試遊は Ingenium が `amicii_headless` 経由で遊ぶ (Excubitor の amicii-server と同じコミットでビルドし、cwd の stages/balance を共有する)。
  bundle の game_id は `amicii` で、試遊感想は `Amicii` に届き段階 1→2 まで進むことを確かめた。
- Conflux の main には `GET /api/projects/:code/tides` と close の口がまだ無い (並行して足される)。
