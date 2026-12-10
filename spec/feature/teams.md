---
type: feature
title: "チーム — プロジェクト主単位の可視化・ルールスコープ・Discord カテゴリ"
description: "プロジェクト+タスクを単位とする「チーム」を新設し、Discord カテゴリ (目標/タスクボード/コスト/direction/管理/セッションフォーラム/タスクフォーラム) を自動プロビジョニングする。チーム独自ルール (typed settings + 自然文 harness_rules) を Cc と Lictor に注入し、WebUI で目標・タスク・セッション・ルールを可視化する。上部メニューは左サイドバーへ改修する。"
service: concordia
domain: chat-platforms
tags:
  - teams
  - discord
  - webui
  - harness
  - director
  - cost
status: planned
related:
  - feature/session-contract.md
  - feature/director-goal-flow.md
  - feature/task-workflow.md
  - feature/plan-gate.md
updated: 2026-11-26
---

# チーム — プロジェクト主単位の管理

> 所属ドメイン: [`chat-platforms`](../domains/chat-platforms.domain.json)

> 2026-08-13 neco 指示。 GoalAndGo で生まれる Director の監督がユーザから可視化しづらい。
> プロジェクトを主単位とする「チーム」で束ねて管理する。

## 0. 原則

チームは新しい実行機構ではなく、 **既存正本 (director case / taskflow / session /
delegation / cost) を束ねる名前空間**である。 director.md の「正本を複製しない」を維持し、
チームが所有するのは自分の設定とチャンネル参照だけ。

### 0.5 簡素化 (2026-09-01 neco 指示)

> 「チームの動作が今形骸化しており巡回があまり有効でない。チームはチーム内で spawn する
> だけにしよう。あと巡回でディレクターがなんかつぶやくやつ (散歩セッション) だけ適用しよう」。

チームの自動動作を **チーム内 spawn + 散歩セッションだけ**に絞る:

- **残す**: チーム forum / `/spawn team:` / チーム面へのカード投稿・コスト報告など、
  spawn とその可視化。散歩セッション ([curiosity-walk.md](curiosity-walk.md)) は
  稼働中の全チーム (本社 + 子会社所有) を対象に適用する。
- **止める**: teams fanout の定時ジョブ 4 本 (朝礼 `team-standup-daily` / 定例
  `team-review-regular` / 課題スカウト / タスク整理) と、Director 巡回の実装セッション
  自動起動・問診 ([director-patrol.md](director-patrol.md) — status: superseded)。
- 子会社所有チームにも同じ簡素化後の姿を適用する (subsidiary-delegation.md §3.1)。

## 1. データモデル

```sql
CREATE TABLE teams (
  id                  TEXT PRIMARY KEY,
  subsidiary_id       TEXT,                   -- NULL=本社 / 値あり=所有子会社
  name                TEXT NOT NULL,          -- 「プロジェクト名+タスク」
  status              TEXT NOT NULL,          -- active | archived
  settings            TEXT NOT NULL,          -- typed settings JSON (§3.1)
  default_supervisor  TEXT,
  discord_category_id TEXT,
  channels            TEXT NOT NULL,          -- {goal, taskboard, cost, direction, management, session_forum, task_forum}
  created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL
);
CREATE TABLE team_repos (
  team_id   TEXT NOT NULL,
  repo_path TEXT NOT NULL,                    -- 複数可・別 org 可 (例: PrivateUnityProject)
  PRIMARY KEY (team_id, repo_path)
);
```

- director_cases / sessions / delegation_runs に `team_id` (nullable) を追加。
  NULL は「チーム未所属」で現行挙動のまま (後方互換)。
- `harness_rules` に `team_id` (nullable) を追加。 NULL = グローバル (現行互換)。
- チームの会社所有権は作成時に固定する。会社間移管は session / Discord surface の可視境界を
  変えるため通常 PATCH では受け付けない。

## 2. Discord カテゴリの自動プロビジョニング

チーム作成 (`/co-team-create` / WebUI / `POST /v1/teams`) で Cc がカテゴリ + 7 面を
冪等に用意する (子会社受付チャンネルの自動用意と同パターン):

| 面 | 中身 (既存部品の張り替え先) |
|---|---|
| 目標チャンネル | director_cases の goal/case 状態カード。 プラン設計カード (plan-gate §2.2) |
| タスクボード | taskflow overview の kanban 状態カード (1 メッセージ更新型、 session-status-card パターン) |
| チーム相談フォーラム | チームで相談する公開スレッド |
| 企画相談、プログラマー、デザイナー、サウンド、プランナー | 職種・企画別の通常チャンネル |
| AI通知 | GitHub の署名付き更新、チームの変更通知、チーム相談の要約 |
| 管理 | 既存の管理職・執行役員限定の面 |

CC-TEAM-DISCUSSION-01 (UX-CC-W1/W4, S1/S5)。Cc はチームに保存したチャンネルIDとカテゴリ・会社の所有関係を照合する。チーム相談と上記5チャンネルだけで、人の投稿と公開スレッドを収集する。通知、ボード、管理、個人用スレッド、別チーム、Bot投稿は収集しない。画像・添付だけの投稿も収集し、添付は id・名前・種類・サイズだけを `attachments_json` に持つ (CDN の URL は期限付きのため保存しない)。再接続で範囲内の履歴を読み戻し、投稿IDと編集時刻で重複を防ぐ。旧構成の履歴は保持する。新規チームには旧セッション・タスクフォーラム、コスト、direction を作成しない。

相談が落ち着いた後の企画差分の共有は [チーム相談のファシリテーション](team-discussion-conversation.md) を参照。

CC-TEAM-NOTICE-01。Cc がリポジトリ別の署名を検証した GitHub イベントは、そのリポジトリに割り当てたチームの AI通知へ配送する。通知にはリポジトリ・イベント種別・操作名を載せる。チームの作成・設定変更も同じ場所に通知する。非公開の管理カードは管理面のままとする。

### プロジェクトの AI 依頼

関連タスク `actio:58bfe938-dd78-40d5-92cd-fcc49583cd4e`。UX-CC-W1/W2、UX-CC-S1/S2。
本社チームの「AI依頼」チャンネルに投稿された依頼は、登録済みの対象プロジェクトへ既存の依頼窓口を通じて届ける。
チームはチャンネルとリポジトリの対応を所有し、依頼窓口は受付と起動、Actio はタスクの状態を所有する。

- **CC-TEAM-AI-01** (CC-INV-01/02) — 直下の登録済みチャンネルで起動権限を持つ人の投稿だけを受け付ける。チームに割り当てたリポジトリから本社プロジェクトが一意に決まらない場合は受付を保留する。投稿本文の指定で別プロジェクトへ振り替えない。
- **CC-TEAM-AI-02** (CC-INV-03/04) — 受付キーは既存の Discord メッセージ ID に基づく。Actio に登録された依頼はチームの「AI作業」フォーラムに一つだけ掲示し、Actio の終端状態で閉じる。作成結果が不明なときは既存投稿を照合する。

### 追加テキストチャンネル

関連タスク `actio:815c2510-1e6b-4b17-a7ae-e0ebec53d44b`。UX-CC-W1 / UX-CC-S1。チームの運用担当者が
`settings.extra_channels` に「連絡」などの名前を設定すると、チームの Discord カテゴリ内で
メンバーが通常のテキストチャンネルとして使える。チーム設定は Concordia が、チャンネルと投稿は Discord が所有する。

- **CC-TEAM-EXTRA-01** — 設定は省略可で最大 20 件。名前は前後の空白を取り除いた後で 1〜100 文字とし、
  重複と予約名を拒否する。予約名は固定チーム面の識別名と Discord での表示名の両方を含む。
  追加チャンネルを `team_surfaces` に登録せず、相談の収集・ファシリテーション・作業受付の対象から外す。
- **CC-TEAM-EXTRA-02** — チームの作成・変更時に、カテゴリ直下の同名のテキストチャンネルを照合し、
  無いものを作る。作成時の権限はカテゴリから継承する。再処理時は Discord の一覧から照合する。
  設定から名前を外すか空配列にしてもチャンネルと投稿は残る。チャンネル自体の撤去は Discord で手動で行う。

チームの作成 (`POST /v1/teams`) と変更 (`PATCH /v1/teams/:id`) は、ヘッダー `x-concordia-admin-token` の管理トークンが
`CONCORDIA_ADMIN_TOKEN` と一致したときだけ受ける (無ければ 401、不一致は 403、Cc 側が未設定なら全て 403)。AI セッションも
loopback の口を呼べるので、チームのルール・設定を本人の判断なしに変えさせない (設計 v0.3 第 1 部 §6、
[config-reference 信頼境界](../setup/config-reference.md))。MCP の更新ツール (旧 `concordia_update_team`) も撤去した。
報告カード (`POST /v1/teams/:id/cards`) と一時停止・再開は対象外。

`PATCH /v1/teams/:id` に `settings` を送るとオブジェクト全体が置き換わる。更新時は現在の
`settings` を取得し、`discord_role_names` など他の項目を含めたオブジェクトに `extra_channels`
を加えて送る。設定を変更しない PATCH は `settings` を省略できる。

- 本社 runtime は `subsidiary_id IS NULL`、子会社 runtime は自分の `subsidiary_id` の team だけを
  provision / event route する。物理 Discord Client を共有しても guild 間で team surface を
  混ぜない。子会社の既定 team は subsidiary delegation の起動時に `options.team` へ入る。
- **カードのチーム面ルーティング** (`src/shared/team-card-routing.ts`): プラン設計カード →
  目標、 判断ログ (taskflow.user_decision) / ask_human・契約質問カード → direction。
  team_id 未設定・surface 未プロビジョニング・チャンネル取得失敗は現行チャンネル
  (セッション webhook / セッションチャンネル) へフォールバックする。 プラン設計カードの
  team は case の team_id を正とし、 無ければセッションの team_id で引く。
  taskflow kanban 状態カードとコスト日次のチーム畳み込みは投稿元カード自体が未実装
  (surface 対応 `タスクボード` / `コスト` はルータ側で予約済み)。
- **spawn 時のチーム選択**: セッション契約に `team` フィールド (session-contract §1)。
  repo からチームが一意なら seed で自動確定、 複数候補・新規は契約の未決フィールドとして
  direction チャンネルへ質問カード。 `/co-spawn` にも team オプションを足す。
- **起動時に決める (2026-08-15 neco 指示)**: セッションはほぼ workspace root (Castra) から
  起動されるため、 起動後にチーム・タスクを付け替える運用では取りこぼす。 `/spawn` の時点で
  以下を確定させる。
  - `team` は登録済みチームの autocomplete (`src/discord/team-choices.ts`)。 値は canonical な
    team id なので slug 改名で壊れない。
  - team 未指定なら**実行チャンネルからチームを引く** (`src/discord/team-channel-binding.ts`)。
    優先順位は 実行チャンネル自身が面 → スレッド親が面 → 所属カテゴリ。 どれにも当たらなければ
    チーム未所属のまま (現行動作)。
  - **team 指定 spawn の cwd / forum (2026-08-22 neco 指示)**: 明示 `project` / `cwd` が
    無い場合、チームに登録された repo が一意ならそのローカル project root を cwd とする。
    repo が 0 件または複数なら誤選択せず、`project` / `cwd` の明示を要求する。起動した direct
    session はチームの「セッション」forum、delegation run は「タスク」forum に作成する。
    対応面が未プロビジョニングなら既存 global forum へフォールバックする。
    チーム forum には global forum と同じ必須タグ (状態タグ + `Cc管理`) を
    `team-provision.ts` が冪等に用意する。 これが無いと `createForumSessionThread` が
    throw し、 `onSessionRegistered` がそれを握り潰すため面が一切作られない。
  - `task` オプションで **Memoria の未完了タスク**を選べる (`src/discord/memoria-task-cache.ts`、
    Discord の 3 秒制限に合わせて stale-while-revalidate)。 選んだタスクは
    ①`current_task` に登録 ②`details` を初回 prompt へ注入 ③`metadata.memoria_task_id` に記録。
  - **正常終了時のみ** Memoria タスクを done にする (`end-session-flow.ts`)。 `session.lost`
    (クラッシュ・切断) では done にしない — 落ちただけで残作業が消えるのを避ける。
- **セッション終了時のチームコスト報告 — 撤去 (2026-12-06)**: 以前は team 所属セッションの終了時に、 そのセッション 1 本の
  消費と当日のチーム累計をチームの `コスト` 面へ投稿していた。 **残量・費用は WebUI で見る。Discord/Slack に投稿しない
  (neco 決定 2026-12-06)。** チームのコストは WebUI のチームのコスト画面で見る。 カード種別 `cost-session` の面は残るが投稿しない。
- phase-compaction の message link 索引は、 チーム面の各カードへのリンクになる
  (「不明点は Discord を遡る」の遡り先が構造化される)。

## 3. チームルール (二層)

2026-11-26 GLabの登録で、未キャッシュの社員IDに対する管理面の権限設定が失敗し、後続面の生成が停止した。管理面の対象者は対象guildに所属する名簿上の権限者に限り、Discordにユーザー・ロールの型を明示する。公開相談面とAI通知を先に作成する。既存チームの settings.retire_empty_legacy_channels を有効にした場合だけ、Ccが記録したカテゴリ直下の「コスト」「direction」を照合し、メッセージと公開・非公開スレッドがない場合に整理する。

CC-TEAM-ROLE-01 (UX-CC-W1/W2)。チーム管理者が settings.discord_role_names に設定した名前に限り、所属会社の Discord に割当なし・権限なし・メンション不可の通常ロールを作れる。同じ名前が既に存在すれば再確認し、権限付き・管理対象・同名複数との衝突は停止する。設定を外せば以後の作成を停止する。

### チームロールの付け外し

CC-TEAM-ROLE-02 (UX-CC-W1、CC-INV-02/04/06、Actio `actio:dfe9bc34-234d-47b0-a09a-f1addb89e4b9`)。チームの運用担当者は `settings.discord_role_names` にあるロールを、チームの所属会社の Discord で付け外しできる。チーム設定が対象名を、所属会社の guild がロールとメンバーの現状態を所有する。ロールは同名一件・非管理対象・権限ゼロ・メンション不可・hoist なしの場合に限る。権限変更やロール削除は範囲外とする。

- `POST /v1/teams/:id/role-assignments` はチーム設定更新と同じ管理経路で受け付ける。`role_name`、`action` (`add` / `remove`)、最大50件の `discord_user_ids`、`reason`、任意の `dry_run` を受け取る。Discord では `/team-role` の `member` でメンションから本人を選べる。実行者の `Manage Roles` を guild で確認する。
- 現在の割当を読み、対象者ごとに `added` / `already_has` / `removed` / `not_has` / `not_member` / `failed` を返す。`dry_run` の `added` / `removed` は予定結果を表し、Discord への割当変更や通知を送らない。Bot の順位・権限不足や Discord のエラーは理由コードを返す。応答が失われた場合は再送前に `dry_run` で現在の割当を照合できる。
- 監査台帳は変更前にチーム ID・操作者 ID・ロール ID・対象者 ID を記録し、対象者ごとに結果を更新する。操作者は Discord ユーザー ID または Cernere ユーザー ID で記録し、既存のローカル管理経路では `http:local-admin` と記録する。自由記述の理由や氏名は記録・投稿しない。AI通知にはロール ID、操作と結果の件数を載せる。通知の失敗は監査結果を取り消さない。

### 表示名の目印によるチームロールの割り当て

CC-TEAM-ROLE-03 (draft、UX-CC-W1、CC-INV-02/04/06、Actio `actio:abe72432-a441-4164-8ada-60644be1f8c6`)。チーム運用担当者は、所属会社の Discord で表示名に目印を入れたメンバーへ登録済みロールを付与できる。チーム設定が目印を、所属会社の guild が表示名と割り当て状態を所有する。

- `settings.discord_member_tags` は `{"Aクリッカー":["ClickerA"]}` のように、登録済みの `discord_role_names` の名前をキーとする。各ロールの目印は最大10件で、各1〜32文字。表示名は guild ニックネーム、global name、username の順に採用する。目印と表示名を NFKC 正規化し、大文字小文字、空白、ハイフン、アンダースコア、中黒を無視して部分一致を判定する。正規化後が空の目印は無視する。依頼対象を含む複数ロールに一致したメンバーは `ambiguous` とし、割り当て対象から外す。
- `POST /v1/teams/:id/role-assignments/by-tag` は既存の管理者認可で `role_name`、`action: "add"`、必須の `reason`、任意の `dry_run` を受け付ける。メンバー一覧は Discord REST で最大1000件ずつ取得する。全ページを取得できないときは HTTP 503 と `members_unavailable`、固定の理由コードを返す。Discord Developer Portal で Bot の Server Members Intent を有効にする必要がある。Gateway での購読は REST の要件から独立している。
- 既存の安全ロール判定と割り当て処理を通し、結果は `results` のユーザー ID と状態、`counts` の `matched / added / already_has / ambiguous / failed` を返す。`matched` は曖昧な候補を除く一致件数で、処理に失敗した一致も含む。プレビューの `added` は予定件数を表す。取得した表示名は照合のみに使い、応答・ログ・監査に記録しない。
- guild の接続や目印の設定が処理中に変わった場合は以後の変更を停止する。応答が失われた場合は `dry_run` で現在の割り当てを確認する。目印の設定を外すと次回から対象に選ばれなくなる。付与済みロールの取り消しは CC-TEAM-ROLE-02 の `remove` を使う。

PrivateUnityProject (Unity・private・別 org・Revisor push ルール別) を成立させる分解:

### 3.1 A 層 — typed settings (機械で強制)

`teams.settings` に型付きで持ち、 下流が読む:

```jsonc
{
  "revisor_lane":   "local" | "github",     // 成果の公開経路 (MELPOT=github の既存判断)。
                                            // 事前審査の要否ではない — 下記参照
  "pr_rules":       { "base": "develop", "push": "revisor" },
  "test_policy":    "confirm-queue" | "custos-unity",
  "worktree":       "allowed" | "repo-root-only",   // Unity は repo-root-only
  "visibility":     "public" | "private",           // 対外資料の秘匿判定に使う
  "vibes_defaults": { "claim_sec": 3600 }
}
```

- **セッション契約の seed 値はチーム settings から引く** (session-contract §3.1)。
  ハーネス述語・delegation invoke も同じ settings を読む。
- `revisor_lane` は **事前審査の要否を決めない**。 GitHub lane のチームでも作業ブランチは
  Revisor local PR として提出し審査を受ける (revisor-local-pr-submission §3)。 lane が
  決めるのは審査を通った後の着地先であり、 審査そのものを飛ばす経路は存在しない。

### 目標アナウンス

仕様案。Actio `actio:d5d6a8bd-9d7d-4ba4-a4c2-72d8c4218297`。
UX-CC-W1/W4/W5、UX-CC-S1/S5/S6。

- CC-TEAM-GOAL-01 (CC-INV-02/06)。運用担当者は対象チームの「目標」チャンネルで `/team-goal` を実行し、登録チーム、ロール、依頼キー、本文を指定する。所属する guild のロール管理権限と投稿先へのアクセスを確認する。チーム設定が登録ロール名を、チーム面が投稿先を、Discord がロールとチャンネルの現状態を所有する。目標面・カテゴリ・会社のいずれかが一致しない場合、同じ guild の他チームとロール名を共有する場合、Bot が登録ロールを通知できない場合は送信前にエラーを返す。本文へのユーザー・ロール・全体メンションの記述は拒否する。投稿時は `allowedMentions.roles` に照合済みロールを一つ指定し、`parse` と `users` を空にする。
- CC-TEAM-GOAL-02 (CC-INV-03/04/07)。配信台帳は guild・チーム・依頼キーで送信前に予約し、投稿先・ロール・本文のハッシュを保存する。同一キーの再実行では確定済みのメッセージ ID を返す。内容や宛先が変わった場合は競合として扱う。送信応答や結果保存が失われた場合は予約を残す。再起動後も同じキーから追加配信は発生しない。運用担当者は対象チャンネルの Bot 投稿と照合し、結果が不明な間は同じ告知を別キーで出さない。切り戻し時に台帳を保持する。

`C-911 resolveGoalTarget(team,request,channel,roles): 所属・目標面・登録ロールが一致する場合に限り通知先を返す`

`C-912 goalMessage(roleId,body,nonce): 許可済みのチームロール一つだけをメンションする`

`C-913 deliveryDecision(receipt,fingerprint): 既存予約の内容を照合し、二重送信を防ぐ`

### 3.2 B 層 — 自然文ルール (harness_rules の team scope)

- ガードプロンプト組み立て時に「グローバル (team_id NULL) + 当該チーム」をマージして
  列挙する。
- **Lictor への注入**: spawn 時に契約と一緒にチームルール文書を Lictor へ渡し、
  system-reminder 相当でセッションに供給する (Lictor の既存 persona / skill 配布経路に
  載せる。 Lictor 側タスクは Lictor リポの task md)。
- チーム設定・ルールの変更は direction チャンネルへ監査カードを投稿する
  (誰が・いつ・何を変えたか)。

## 4. WebUI

### 4.1 `/teams` ページ

- 一覧: チームカード (目標数 / 進行中 case / active セッション / 今日のコスト)。
- 詳細タブ: **目標・case kanban** (director-goal-flow §3 の `/director` ページ構想を
  チーム詳細タブとして吸収) / **セッション一覧** / **コストグラフ** / **ルールエディタ**
  (A 層 typed form + B 層自然文リスト。 harness_rules エディタの流用)。
- すべて read model。 既存 Sessions / Taskflow / CostFeed のクエリに team フィルタを
  足すのが実装の大半で、 新しい集計正本は作らない。
- 実装 (2026-08-14, teams-webui): カードメトリクスは `GET /v1/teams` が
  `metrics` (src/db/team-metrics-repo.ts の read model) を同梱。 コストグラフは
  `GET /v1/teams/:id/cost` = cost_usage_samples の累積 cost_tokens をセッション毎
  差分でバケット化したチーム畳み込み。 kanban は `GET /v1/director/cases?team_id=`、
  セッションは `GET /v1/sessions?team_id=`、 B 層は `GET /v1/harness-rules?team_id=`
  (グローバル + 当該チームのマージ)。 チーム選択はヘッダ常設の
  `web/src/lib/TeamFilterContext.tsx` (localStorage 永続) で、 Sessions / Taskflow /
  CostFeed が購読する。 Taskflow の team 帰属は run.team_id → session.team_id の順。
- `GET /v1/teams` は本社 team、`GET /v1/teams?subsidiary_id=<id>` は指定子会社の team を返す。
  子会社編集画面から `subsidiary_id` 付きで作成でき、最初の team は既定へ設定する。
- spawn / delegation が `subsidiary_id` と `team` を同時に受け取る場合は所有者の一致を
  canonical 起動境界で検証する。本社用 `/v1/spawn` は子会社所有 team を受け付けない。

### 4.2 メニュー改修 — 左サイドバー化

- 上部メニュー (ページ 20 枚超で限界) を左サイドバーへ。 デスクトップは常設・折りたたみ可、
  モバイルはハンバーガー → オーバーレイのスライドイン。 foundation.css のトークンで組む。
- セクション分け (案): **チーム** (Teams / Sessions / Taskflow / Delegation) /
  **レビュー・PR** (PrQueue / RevisorConfig / Reports) / **運用** (Monitor / CostFeed /
  SessionLogs / WsCleanup) / **設定** (Settings / Discord / Slack / Staff / Skills /
  Manuals / ModelCatalog / ほか)。
- チーム選択をグローバルフィルタとして他ページに効かせる (チーム主体の可視化)。

## 4.5 一時停止 + チーム管理チャンネル (2026-08-27 neco 指示)

> 「作業していないチームは一時的に止められるようにする」+「チーム管理用のチャンネルを用意」。

- `teams.suspended_at` (epoch-ms, NULL = 稼働中)。 **アーカイブではない** — 手動 spawn・
  チーム面・設定・カード投稿はそのまま生きる。 止まるのは定時 fanout だけ。
- 一時停止中のチームは cron の teams fanout (朝礼 `team-standup-daily` / 定例
  `team-review-regular` / `director-issue-scout-weekly` / `director-task-organize-daily`)
  の対象から外れる (`scheduler/cron-fanout.ts` が `suspended_at` で filter)。
- API: `POST /v1/teams/:id/suspend` / `POST /v1/teams/:id/resume` (id / slug 可、 冪等)。
  状態が変わったときだけ `team.changed` (fields: `["suspended_at"]`) を流す。
- Discord: 「状態」カテゴリに **チーム管理** チャンネル (`team_admin_channel_id`) を
  自動プロビジョニング (子会社 slim 構成では作らない)。 1 メッセージ更新型のパネル
  (`team-admin-panel.ts`) にチーム一覧 (🟢 稼働 / ⏸ 一時停止中) と一時停止 / 再開
  ボタンを出す。 再描画は boot と `team.created` / `team.changed` 起点。
- ボタンの権限は社員名簿の `session_end` capability (管理職以上)。 セッションを止められる
  役職がチームの定時ジョブも止められる、 という対応。 未配線は deny (fail-closed)。

## 5. 実装フェーズ

| Phase | 内容 | 依存 |
|---|---|---|
| a | teams / team_repos テーブル + API + Discord プロビジョニング + 契約 `team` フィールド | session-contract |
| b | harness_rules team scope + typed settings + 契約 seed 接続 + Lictor 注入 | a |
| c | WebUI `/teams` + 各ページの team フィルタ | a |
| d | 左サイドバー化 (他と無依存・先行可) | なし |

## 6. 受け入れ基準

- [ ] チーム作成でカテゴリ + 7 面が冪等に用意され、 再実行しても重複しない。
- [ ] spawn 時に repo からチームが seed 確定し、 曖昧なら direction チャンネルに質問カード
      が出て、 回答で契約が埋まる。
- [ ] チーム settings の `revisor_lane` / `worktree` / `test_policy` が契約 seed・ハーネス・
      Revisor 提出経路に効く (PrivateUnityProject 相当の設定で Unity 運用が成立する)。
- [ ] チームの自然文ルールがガードプロンプトと Lictor 注入の両方に載る。
- [ ] WebUI `/teams` で目標・case・セッション・コスト・ルールが 1 画面で管理できる。
- [ ] メニューが左サイドバー化され、 モバイルでスライドイン表示になる。
- [ ] team_id NULL の既存データ・既存フローが無変更で動く (後方互換)。
