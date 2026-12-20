---
type: plan
title: "無人起動の定義・本人の券・実装カード・ウィジェットの入口 — 実装の作業指示 (Neon 向け)"
description: "設計書 2026-12-19-unattended-launch-and-owner-ticket.md を 9 段に分けて実装するための指示。1 段 = 1 PR。段 8・9 は持ち主の判断のあと。"
service: concordia
domain: governance
tags:
  - task-instructions
  - neon
  - personal-contract
  - control-cards
  - widget-bridge
status: planned
related:
  - ../2026-12-19-unattended-launch-and-owner-ticket.md
  - ../../feature/personal-contract-auto-stop.md
  - ../../feature/control-cards.md
  - ../../feature/cost-observability.md
  - ../../feature/agent-instructions-bridge.md
  - ./2026-12-19-nexus-missing-parts.md
updated: 2026-12-19
---

# 実装の作業指示 (Neon 向け)

## 頼むこと

Concordia に次の 4 つを作る。設計は [設計書](../2026-12-19-unattended-launch-and-owner-ticket.md) にある。先に全部読むこと。

1. **本人の券**: 本人の指示 1 件につき 1 枚、Concordia が作る使い捨ての記録。Web からの指示や、MCP を通った dots の指示と一緒に作られ、指令ブリッジから来た出し手の依頼とカイゼンの提案では持ち主の承認で作られる。
2. **実装カード**: 実装の仕事を起動する場所。持ち主がカードの上で工程 (設計・実装・反証) を選んで実行する。
3. **本人のウィジェットからの入口**: iPhone のウィジェットからタスクを登録し、指示を出す。
4. **朝の確認**: カイゼンの提案と、出し手 (dots・Duet・Muse・Grok・Gemini の Agent) の依頼を起動せずに貯め、毎朝まとめて知らせる。

なぜ作るか: 今の Concordia は「持ち主本人の直接の操作以外は起動しない」作りで、無人の仕事を一律に断っている。持ち主は 2026-12-19 に、無人であることだけでは断らず、本人の証拠の有無で扱いを分けると決めた。

## 決まっていること

設計書の「決定と提案の区別」の表が正本。実装で迷ったら次に従う。

- 「本人」は証拠で決める。要求の本文の名乗りでは決めない。
- 証拠の無い依頼は起動せず、提案として貯める。持ち主が実行を押したものだけ動かす。
- 本人の指示の証拠は券の 1 種類。券は、Web からの指示 (WebUI の `/control`・本人のウィジェット) と、MCP を通った dots の指示 (段 9) と一緒に作られ、指令ブリッジから来た出し手の依頼とカイゼンの提案では持ち主の承認 (実装カードの「実行」) で作られる。
- 券は Concordia の中だけで作って使う。持ち主が券を手で発行して dots に渡す形は作らない。券を外へ渡す値 (トークン) も、券だけを作る口も作らない。
- 承認するのは持ち主本人 (2026-12-19 に持ち主が確認)。承認として数えるのは、本人の証拠がある要求が実装カードの「実行」を呼んだときだけ。出し手・司令塔など AI の側の承認では券を作らない。
- 指示の出し手は dots・Duet・Muse・Grok・Gemini の Agent の 5 つで、同列に扱う。窓口は dots。出し手の名前で扱いを変えない。券の作り方は、依頼が通ってきた経路の証拠で決める (設計書の「指示の出し手」)。
- 指令ブリッジから来た出し手の依頼は、本文に何が書いてあっても、承認まで起動しない。出し手が券を作る・券を名乗る経路を作らない。
- 出し手の Grok・Gemini は、作業する側の `lictor grok`・Neon (`lictor agy`) とは別物。名前が同じでも経路と権限を混ぜない。
- 実行先は本社 PC と、持ち主が自分で管理する拠点。事業者のクラウド (Claude の定時タスクの発火、Codex Cloud) は実行先に入れない。
- 起点を `self` にする新しい経路は券だけにする。入口ごとの証拠 (管理トークン、ウィジェット呼び出し元トークンと端末の鍵) は、券を作ってよいかの判定に使い、券の `evidence` に残す。
- 役割の分担: Concordia はタスクの進捗の管理 (提案・実装カード・朝の確認)、Nexus はエージェントの起動と管理 (券・司令塔の起動)、Revisor は PR の管理、Excubitor はサービスの起動の管理 (設計書の「役割の分担」)。Nexus のタスクランナー (`nexus-runner`) は、まだ司令塔 (対話セッション・委託) を起動できず、MCP の口も無い。券と起動は当面 Concordia の中に作る。Nexus の側の作業は [Nexus の作業指示](./2026-12-19-nexus-missing-parts.md) にある。
- 券のデータの形 (`owner_tickets` の列、入口の種類の名前) と不変条件は、Nexus の側 (Nexus の作業指示の段 N2) と同じにする。コードは共有しない。片方で形を変えるときは、もう片方の指示書も直す。
- 券の use case と起動の呼び出しは、提案・カードの側から 1 つの口 (interface) でだけ呼ぶ。提案・カードのコードが、券の保存先や起動の実装を直接触らない。あとで口の向こうを Nexus に差し替えられるようにするため。
- 期限の既定は、提案 7 日・朝のまとめ 8 時 (どちらも設定で変えられる)。
- 反証は司令塔 (Claude・Neon) の側が行う。dots と Astra に任せない。

## 範囲に入れないもの

- 持ち主が内容を決めた定時タスクの扱い、カイゼンと dots の判断以外の無人の仕事の扱い (設計書の未決 1・2)。今の関所のまま残す。
- 提案のカード以外のカードの捌き (dots のまま)。
- ウィジェットでの朝の確認。
- Discord・Slack からの指示・承認で券を作ること (Web だけを作る)。
- iPhone 側のスクリプト (リポジトリの外。口の説明を仕様書に書くまでが範囲)。
- 事業者のクラウドへの投入を実行先に選ぶこと。段 1〜7 では、実行先は本社 PC の委託だけを作る。
- 拠点を実行先にすること (段 8)。持ち主の判断が要る (設計書の未決 7・8)。判断が出るまで着手しない。
- dots を 4 つのサービス (Excubitor・Concordia・Nexus・Revisor) と MCP でつなぐ作業のうち、Concordia の外のもの (ほかのサービスの口、ChatGPT の側のコネクタ)。Concordia の口 (段 9) までが範囲。
- Duet の今の直接の起動 (リモート呼び出し元トークン付きで起動の口を叩く経路)。手を入れない。
- 他人起点 (依頼窓口に人が書いた依頼・GitHub Issue・子会社・連合の拠点) の関所。触らない。
- Nexus の側の実装 ([Nexus の作業指示](./2026-12-19-nexus-missing-parts.md) が扱う) と、2026-12-14 の計画群 (`spec/plan/2026-12-14-nexus-split.md`・`2026-12-14-operating-modes.md`) への対応。

## 進め方

- **1 段 = 1 PR。** 下の段の順に進める。前の段が main に入ってから次の段に着手する。
- 着手の前に、設計書とこの指示書が main に入っていることを確かめる。入っていなければ着手せずに報告する。
- 作業場所はローカルの `main` を基点にした worktree。場所は `E:/Document/Ars/.wt-Concordia-<目的>` (ワークスペースの直下。外に作ると審査が失敗する)。名前に他のリポジトリ名を入れない。
- feature ブランチは push しない。Revisor の local PR に出す。PR の本文には `## 実装内容` と `## 受け入れ条件` の 2 つの節を必ず入れる。
- Revisor は Test OK になると自動でマージすることがある。出す前に main を取り込み、出した後で rebase しない。
- 新しいコードは 1 ファイル 1 責務。判定は純関数に切り出し、口 (API) と保存 (repository) を分ける。既存の近い実装に合わせる (下の「読むもの」)。
- 必須の前提 (トークン・保存先・設定) が欠けたら、黙って別の動きにせず、その場で断る。
- 秘密 (端末の鍵・トークン) の平文を、保存・ログ・エラー応答・通知・テストの固定値に出さない。テストの偽の秘密は実行時に組み立てる (リテラルで書くと情報流出の検査で落ちる)。

### このリポジトリで落ちやすい点

- **migration**: 足したら `FROZEN_MIGRATIONS` と `SCHEMA_FINGERPRINT` も更新する。出す直前に main の `SCHEMA_VERSION` を見て番号の衝突を確かめる。
- **新しい env・設定値**: 設定レジストリへの登録を同じ PR に入れる。コードだけの PR では検査が走らず、後の PR で落ちる。
- **受入の台帳** (`cc.acceptance.json`): 変えた実装ファイルごとに、対応するテストを載せる。新しいファイルは `spec/domains/*.domain.json` の所属にも入れる。
- **型チェック**: `node node_modules/typescript/bin/tsc --noEmit -p tsconfig.json` と `-p tsconfig.test.json` を直接叩く。
- **テスト**: `vitest` はルートの設定で web のテストも拾う。web のテストはファイルの中で環境を指定する。
- **資格情報の配り先**: プロセスに渡す秘密を増やしたら `src/db/credential-distribution.ts` の表を更新する。
- **ファイルの探索**: GNU の `find` を使わない。範囲を `src/` や `spec/` に絞って検索する。
- **HTTP**: 手元から Concordia を叩くときは `E:/Document/Ars/tools/ludiars-http/bin/ludiars-http.exe` を使う。
- **サービスの再起動**: Excubitor を通す。自分でプロセスを起動・停止しない。

## 読むもの

| 何のため | ファイル |
|---|---|
| 起点の決め方と今の関所 | `spec/feature/personal-contract-auto-stop.md`、`src/personal-contract/launch-origin.ts`、`launch-actor.ts`、`delegation-origin.ts`、`inject-origin.ts`、`src/api/launch-origin-request.ts` |
| トークンの作り (手本) | `src/shared/remote-caller-token.ts`、`src/shared/internal-actor-token.ts`、`src/shared/secure-compare.ts` |
| 管制カード | `spec/feature/control-cards.md`、`src/control-cards/` (`card-domain.ts`、`service.ts`、`card-sync.ts`、`card-triage-dispatch.ts`)、`src/api/control-cards.ts` |
| カイゼンの流れ | `src/scheduler/agent-jobs/kaizen-applier.ts`、`kaizen-proposal.ts`、`kaizen-runtime.ts` |
| セッションの起動 | `src/api/register-core.ts` の `/v1/admin/spawn-session`、`src/desk/runtime.ts` の `launch` |
| 出し手の受け口 | `spec/feature/agent-instructions-bridge.md`、`spec/feature/request-desk.md`、`src/api/agent-instructions.ts`、`src/agent-instructions/` |
| ウィジェットのブリッジ | `spec/feature/cost-observability.md` の SPEC-COST-WIDGET-BRIDGE、`tools/widget-bridge.mjs`、`tools/widget-bridge-data.mjs`、`tools/widget-bridge.test.mjs`、`excubitor.catalog.yaml` の `concordia-widget-bridge` |
| Actio のタスクの作成 | `src/api/taskflow-actio.ts`、`src/taskflow/store.ts` |
| プロジェクトコードの解決 | `src/projects/project-resolver.ts` |

ファイル名は 2026-12-19 のローカル main のもの。違っていたら、実際のコードを正として読み替える。

## 段 1: 本人の券

**作るもの**

- 保存: `owner_tickets` (設計書の「券の使われ方」の列)。券は外へ渡す値を持たない。
- use case: 「券を作って使用済みにする」を 1 つの操作として提供する。券のモジュールは提案・カードのモジュールに依存しない (向きは、提案・カード → 券と起動の口)。呼び出し側のトランザクションの中で動くこと (段 2 が、提案を承認済みにする更新と同じトランザクションで呼ぶ)。入力は、入口の種類 (`web-instruction` / `widget-instruction` / `card-approval`)、本人と確かめた証拠の種類、提案の ID、`request_id`、プロジェクト。
- 同じ提案・同じ `request_id` でもう一度呼ばれたら、新しい券を作らず、最初の券を返す。
- 起点の判定 (`resolveLaunchOrigin`) に「使用済みにしたばかりの券」を証拠として足す。券の ID を受け取った起動だけが `self` になる。起動したセッションの metadata に券の ID を残す。
- 読み取りの口 (loopback、管理トークン): `GET /v1/owner-tickets` (一覧。監査用)。券を作る口は HTTP に出さない。

**作らないもの**: 券のトークン (平文・ハッシュ・期限・失効)、券を手で発行する画面、出し手の依頼に券を付ける口。

入口の種類は、あとの段で `remote-instruction` (段 9) が増える。種類を足すときにテーブルの作り直しが要らない形にしておく。

**受け入れ条件**

- 同じ提案・同じ `request_id` で 2 回呼んでも、券は 1 枚だけ。同時に 2 つ呼ばれても 1 枚だけ。
- 使用済みの券の ID で 2 回目の起動をしようとすると、起動せず、最初の結果を返す。
- 券の保存先を読めない・書けないときは `owner_ticket_unavailable` で断る。券なしで起動する形に落とさない。
- 券の ID を持たない要求は、この経路では `self` にならない (既存の証拠による判定は変えない)。
- 券を作る HTTP の口が無いことをテストで確かめる (本文に何を書いても券ができない)。

## 段 2: 起動の提案と実装カード

**作るもの**

- 保存: `launch_proposals` (種類 `owner-task` / `kaizen-fix` / `agent-request`、本体、状態、選んだ工程・司令塔・実行先、出所のキー)。状態は `pending` → `approved` → `launched` / `launch_failed`、または `dismissed` / `expired`。
- カードの出所に `agent-proposal` と `owner-task` を足す。`kaizen-proposal` を含む 3 つは、提案の状態が `pending` を抜けたらカードを閉じる。提案の行を持たない従来のカイゼンのカードは、今までどおり「済み」で閉じられること。
- 口 (loopback、管理トークン): `POST /v1/launch-proposals/:id/run` (`{stages, commander, note?}`)、`POST /v1/launch-proposals/:id/dismiss`、`GET /v1/launch-proposals`。
- 実行の処理: 工程を保存する → 提案を承認済みにし、同じトランザクションで券を作って使用済みにする (登録したタスクは `web-instruction`、カイゼンと出し手の依頼は `card-approval`) → 司令塔を起動する (起点 `self`、metadata に券の ID と提案の ID)。起動は既存の起動の経路を使い、新しい起動の実装を作らない。
- 司令塔への依頼文を組み立てる純関数。入力は工程の組・提案の本体・追加の指示。入れない工程は「やらない」と明記する。文面は設計書の「工程の選択」の表と箇条書きに従う (反証は別のセッションで行う、差し戻しは 2 回まで、超えたら人間の判断を求める)。
- 期限: `pending` のまま 7 日たった提案を `expired` にする。
- Web の `/control` に実装カード: 依頼の本文 (承認の前に読める)、工程 3 つの入れる・入れない (既定は 3 つとも入れる)、司令塔 (Claude / Neon)、追加の指示、「実行」と「見送る」。

**作らないもの**: 工程を Concordia が機械的に進める仕組み。工程は司令塔が依頼文に従って進める。進み具合の表示は既存のプランと進捗に任せる。

**受け入れ条件**

- 工程を 1 つも選ばない実行は 400 で断る。未知の工程名も断る。
- 同じ工程の組・同じ本体・同じ追加の指示からは、同じ依頼文ができる (テストで文面を固定する)。
- 実行を 2 回押しても起動は 1 回だけ。2 回目は最初の結果を返す。
- 起動に失敗したら `launch_failed` になり、カードに理由が出る。黙って `pending` に戻さない。
- 管理トークンの無い要求は実行も見送りもできない。
- 実行で起動したセッションの `launch_origin` が `self` になる。

## 段 3: 本人のウィジェットからの入口

**作るもの**

- ウィジェット呼び出し元トークン: env `CONCORDIA_WIDGET_CALLER_TOKEN`、ヘッダー `x-concordia-widget-caller`。作りは `remote-caller-token.ts` と同じ (起動時に env から取り出して消す、無ければ受けない、32 文字未満は未設定扱い)。
- 端末の鍵: 保存 (ハッシュ・端末の名前・発行と失効の時刻)、発行と失効の口 (管理トークン)、Web の `/control` での発行と失効。
- Concordia の本人の入口の口 (loopback): `GET /v1/owner-entry/options`、`POST /v1/owner-entry/tasks`、`POST /v1/owner-entry/instructions`、`POST /v1/owner-entry/session-inputs`。どれもウィジェット呼び出し元トークンが要る。POST は加えて端末の鍵 (ヘッダー `x-concordia-owner-device`) が要る。
  - `tasks`: プロジェクトコードからリポジトリを引き、Actio のタスクを作る。種類が実装なら提案 (`owner-task`) も作る。
  - `instructions`: 提案を作り (タスクの参照があればその提案を使い)、段 2 の実行と同じ処理で司令塔を起動する。券の種類は `widget-instruction`。
  - `session-inputs`: 持ち主本人のセッション (`isOwnerPersonalSession`) にだけ入力を渡す。inject の出所は新設の `owner-widget`。この出所は、ウィジェット呼び出し元トークンが一致した要求だけが名乗れるようにする。
- ウィジェット呼び出し元トークンと端末の鍵がそろった要求だけが、券 (`widget-instruction`) を作れる。起点は段 1 の券で `self` になる。起点の判定 (`resolveLaunchOrigin`) にウィジェット用の枝を別に足さない。
- ブリッジ (`tools/widget-bridge.mjs`): `GET /cc-entry`、`POST /cc-task`、`POST /cc-instruction`、`POST /cc-session-input`。ブリッジは `Tailscale-User-Login` を確かめ、本文の大きさ (16 KiB) と JSON の形を確かめてから、Concordia の口へ転送する。端末の鍵は `Authorization: Bearer` で受け、そのまま `x-concordia-owner-device` に載せ替える。保存もログもしない。
- `excubitor.catalog.yaml` と資格情報の配り先の表の更新。トークンの値そのものは人間が Excubitor で設定する (指示書の最後の「人間に頼むこと」)。
- 仕様書 (`spec/feature/cost-observability.md` の SPEC-COST-WIDGET-BRIDGE) に、口ごとの要求と応答の例、エラーの一覧を書く。iPhone 側のスクリプトを書く人がこれだけで作れること。

**受け入れ条件**

- `Tailscale-User-Login` が持ち主でない POST は 403。ヘッダーが合っていても端末の鍵が無い・違う・失効済みの POST は 403。鍵が 1 本も発行されていないときは POST を全部断る。GET は今までどおり動く。
- ブリッジを通らず Concordia の口を直接叩いても、ウィジェット呼び出し元トークンが無ければ断られる。
- 同じ `request_id` の POST を 2 回送っても、タスクも起動も 1 回だけ。
- 子会社・相談 API・別アカウントのセッションは `options` に出ず、`session-inputs` で指定しても断られる。
- 起動したセッションの `launch_origin` が `self`、metadata の入口が `widget` になる。
- 既存の 2 つの GET と、既存のテスト (`tools/widget-bridge.test.mjs`) が通る。
- inject の出所の一覧を固定しているテスト (`inject-origin.test.ts`) を、`owner-widget` を足した形に更新する。

## 段 4: カイゼンと出し手の依頼を提案にする

**作るもの**

- カイゼン (`kaizen-applier.ts`): 修正案を自動で投入するのをやめ、指示の本文ごと提案 (`kaizen-fix`) にする。依存関係点検 (`deps-sweep-daily`) も同じ。
- 出し手の名前に `grok` と `gemini` を足す (`src/agent-instructions/instruction-policy.ts` の `INSTRUCTION_AGENTS`)。出し手ごとの受け口・鍵・判定は作らない。出し手の名前を固定で並べている箇所 (Discord のチャンネル、状態の表示、テスト) を合わせる。
- 出し手の依頼の受け口 (`POST /v1/instructions/desk-requests`): 依頼を提案 (`agent-request`) として `pending` で作り、出し手の名前を `issuer` に残し、「受け付けた、持ち主の確認待ち」を返す。起動しない。本文に券・承認・持ち主の指示を名乗る文が書いてあっても扱いを変えない。
- この経路は依頼窓口 (`desk_requests`) の起動を通さない。依頼窓口の実効 OFF と、人が書いた依頼の関所は変えない。

**受け入れ条件**

- カイゼンの結果を適用しても、クラウドへの投入も委託も起きない。提案とカードだけができる。
- 指令ブリッジから来た依頼は、5 つの出し手のどの名前でも起動しない。提案とカードだけができる。出し手の名前で結果が変わらない。
- `grok`・`gemini` の名前の依頼を受け付ける。知らない名前は今までどおり断る。
- 同じ `request_id` の再送で、提案が増えない。
- 持ち主が実装カードで承認すると、1 回だけ起動し、起点が `self`、券の種類が `card-approval` になる。
- 管理トークンの無い要求 (出し手の受け口、指令ブリッジの鍵だけを持つ要求、セッションからの要求) が承認の口を叩いても、券も起動もできない。

## 段 5: 朝のまとめ

**作るもの**

- 決まった時刻 (設定、既定は 8 時) に、`pending` の提案を 1 通にまとめて管制チャンネルへ出す。0 件なら出さない。深夜帯の規則 (`src/shared/quiet-hours.ts`) に従う。
- 提案のカード 3 種類を、個別の催促と dots の捌き (`card_triage`) の対象から外す。
- Web の `/control` に「朝の確認」の欄 (`pending` の提案を種類ごとに並べる)。

**受け入れ条件**

- 同じ日に 2 回出ない (再起動をまたいでも)。
- dots へ積む `card_triage` の指令に、提案のカードが入らない。ほかのカードは今までどおり入る。
- 提案のカードに 24 時間ごとの催促が出ない。

## 段 6: 鎖の根元を塞ぐ

設計書の「なりすましの穴」の 1 と 2。Lictor (別のリポジトリ) の変更を伴う。**着手の前に、進め方を持ち主に確かめること。**

**作るもの**

- セッションごとの秘密: 登録のときに Concordia が発行して Lictor へ返す。そのセッションとして出す要求 (委託・クラウド投入・タスクの作成) に Lictor が添える。Concordia は親セッションの ID と秘密の組を確かめる。
- 本人の印: 持ち主が端末で開いたセッションを Lictor が登録するとき、本人の印を受け取る仕組み。記録なしのセッションを本人扱いにしない。
- 切り替えは 2 回に分ける。先に Lictor が秘密と印を送るようにし (Concordia は受け取るだけで断らない)、すべてのセッションが送るようになってから、設定で強制を ON にする。強制の既定は OFF。

**受け入れ条件**

- 強制が ON のとき、秘密の無い・違う要求は、親セッションの ID が正しくても本人の依頼として扱われない。
- 強制が OFF のとき、今までどおり動く (既存のテストが通る)。
- Concordia と Lictor の連携に触るので、登録・inject・起動時の env・セッションのイベント・WebSocket の再現テストを同じ PR に入れる。

## 段 7: 仕様書の書き換え

- `spec/feature/personal-contract-auto-stop.md` を新しい定義 (設計書の「定義」と「本人の証拠」) に合わせて書き換える。「入口ごとの起点」と「止めた機能の一覧」の表を、段 1〜6 で変えた行について更新する。
- `spec/feature/control-cards.md`、`agent-instructions-bridge.md`、`request-desk.md` の該当する節を更新する。
- 設計書の不変条件 (CC-UL-INV-01〜20) を、実装したファイルと対応づけて feature の仕様書へ移す。

## 段 8: 自己管理の拠点を実行先にする

**着手の前に、持ち主の判断 (設計書の未決 7・8) を確かめること。** 下は、設計書の案 (拠点の Concordia で承認して券を作る) のとおりに作る場合の指示。

**作るもの**

- 本社: 実行先に拠点を選んだ提案を、拠点へ渡す。渡すのは提案 (AI を動かさない依頼の通知) で、起動の指令ではない。渡した提案は本社の側で「拠点で承認待ち」になる。
- 拠点: 届いた提案を自分の `launch_proposals` に `pending` で積み、カードを出す。持ち主が拠点のカードで実行すると、拠点の Concordia が券を作って起動する (段 1・2 と同じ処理)。
- 拠点 → 本社: 提案の状態 (承認待ち・起動済み・起動失敗・見送り・期限切れ) だけを返す。
- 実装カードの実行先の選択: 接続中で、持ち主が一致する拠点だけを選べる。使えない拠点は選べない表示にする。

**変えないもの**: 拠点が本社からの起動を `other` として断る動き (J7)、本社からの返信・回答を拠点の個人契約のセッションへ渡さない動き。本社が作った券を拠点が信用する経路は作らない。

**受け入れ条件**

- 本社から渡した提案だけでは、拠点で何も起動しない。
- 拠点のカードで実行すると、拠点で 1 回だけ起動し、券は拠点の `owner_tickets` にできる。本社の `owner_tickets` には券ができない。
- 拠点が未接続のときに選んだ提案は、黙って本社 PC で動かさない。
- 連合の既存のテストが通る。連合と Lictor の連携に触るので、再現テストを同じ PR に入れる。

## 段 9: MCP を通って届いた dots の指示をすぐ実行する

持ち主は 2026-12-19 に、dots を Excubitor・Concordia・Nexus・Revisor と MCP でつなぎ、MCP を通った dots の指示はカードの承認を挟まずに動かす、と決めた (dots のセッションと作業の開始は人間の指示で行われるため)。

役割の分担では、エージェントの起動は Nexus の口が受け (Nexus の作業指示の段 N4)、Concordia の口はタスクの進捗 (タスクの登録、提案と進み具合の読み取り) を受ける。Nexus の口ができるまでの間は、この段で作る Concordia の口が起動も受ける。この段は Concordia の口だけを作る。

**決めること (着手の前に持ち主に確かめる)**: MCP をサービスごとに立てるのか、今ある本人のリモート MCP (Excubitor) 1 つに 4 つのサービスの道具をまとめるのか (設計書の未決 10)。どちらでも、下の Concordia の口の形は変えない。

**作るもの**

- Concordia の口 (loopback): 本人の入口の証拠 (今はリモート呼び出し元トークン) が一致した要求から、提案を作り、券 (`remote-instruction`) を作って使用済みにし、段 2 と同じ処理で司令塔を起動する。工程・司令塔・実行先は依頼の希望を使い、無ければ既定 (工程 3 つとも)。
- 起動は「決まっていること」の 1 つの口を通す。Nexus の口ができたら、口の向こうを Nexus に差し替え、Concordia には提案の記録と進み具合を残す。この段で、Nexus を直接呼ぶコードは書かない。
- タスクの進捗を読む口 (提案の状態、起動したセッションの進み具合) を、同じ証拠で読めるようにする。読むだけで、起動も設定の変更もしない。
- トークンの無い要求、指令ブリッジの鍵だけを持つ要求は、この口では断る。

**Concordia 側の実装対応 (`actio:ea491029-51f4-40f3-86e2-f5401969aa7d`)**

- 券種別 (`src/personal-contract/owner-ticket.ts`): `remote-instruction` と証拠 `remote-caller-token` を追加 (`evidenceAllowedForIssuedVia("remote-instruction", "remote-caller-token")` のみ許可)。DB migration なし。
- 指示の即時実行口 (`POST /v1/remote-owner-entry/instructions`, loopback・`x-concordia-remote-caller` 必須・`Cache-Control: no-store`): `request_id` でべき等実行し、`ProposalLaunchPort` の 1 つの口経由で司令塔を起動する (`owner_entry: "remote-mcp"`, 起点 `self`)。
- タスク進捗の読み取り口 (`GET /v1/remote-owner-entry/progress`, `GET /v1/remote-owner-entry/proposals/:id`): 同じ証拠で提案の状態と起動セッションの進み具合 (`status` / `work_phase` / `plan` / `progress_status`) を読み取り専用で返す。

**受け入れ条件**

- トークンが一致した要求は、カードの承認なしで 1 回だけ起動し、起点が `self`、券の種類が `remote-instruction` になる。
- 起動の呼び出しが 1 つの口を通る (テストで口を偽物に替え、券の ID と提案の ID が渡ることを確かめる)。
- 同じ `request_id` の再送で、提案も券も起動も増えない。
- 本文に出し手の名前を何と書いても、トークンの無い要求は起動しない。

## 止まって報告する条件

次のときは、推測で進めずに作業を止め、分かったことを書いて報告する。

- 設計書と実際のコードが食い違い、どちらに合わせても設計の意図が変わるとき。
- 起動の経路を再利用できず、新しい起動の実装が要ると分かったとき。
- 他人起点の関所、依頼窓口の実効 OFF、子会社・相談 API・別アカウントの判定を変えないと通らないとき。
- 既存のテストを消す・弱めることでしか通らないとき。
- migration の番号や台帳が main と衝突して、自分の変更だけで直せないとき。

## 完了の報告

段ごとに、次を書いて報告する。

- 変えたファイルと、それぞれの役割 (1 行ずつ)。
- 受け入れ条件ごとに、確かめたテストの名前。確かめていない条件があれば、そのまま書く。
- 実機で確かめたこと・確かめていないこと。
- 設計書から変えた点と、その理由。
- 人間に頼むこと。

## 人間に頼むこと (Neon はやらない)

- ウィジェット呼び出し元トークンの値を Excubitor で設定する。
- 端末の鍵を発行して iPhone のスクリプトに入れる。スクリプトを新しい口に合わせて直す。
- Tailscale Serve の経路が POST を通すことを確かめる。
- サービスの再起動と反映 (Excubitor の操作)。
- 出し手の Grok と Gemini の Agent に、指令ブリッジの口と鍵を設定する。呼べるかどうかは確かめていない。
- 拠点の登録と、連合の設定の有効化 (段 8)。
- 窓口の dots を 4 つのサービスと MCP でつなぐ (段 9。Concordia の外の口と、ChatGPT の側のコネクタの設定)。ChatGPT から呼べるかどうかは確かめていない。
