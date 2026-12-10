---
title: Concordia オートループモード
type: feature
id: CC-AUTO-LOOP
service: concordia
domain: auto-loop
status: draft
---

# オートループモード

> **2026-12-06 (T9a)**: オートループ (スタンピードを含む)は、個人契約 (この PC の CLI ログイン) では止めている。別アカウントで起動する経路ができたら再開する。[個人契約での自動起動の停止](personal-contract-auto-stop.md)

Actio 参照 `actio:c6e35b1c-e932-40f5-9724-7078596f8745`

設定と状況の Actio 参照 `actio:352ac91a-3519-4571-a3d3-8cbe1b186134`（UX-CC-AL-01）。

承認待ち廃止の Actio 参照 `actio:d13b8527-2ce5-423a-8f12-edfb115dab39`。

スタンピードモードの Actio 参照 `actio:c05ef863-7dec-4456-9b99-14593cc65e08`（CC-AL-INV-11）。

事前の人間確認と停滞の打ち切りの Actio 参照 `actio:4ce4a878-1ac6-472c-8a2b-58c103c43987`（CC-AL-INV-12/13）。

日次の期限付き回帰テストの Actio 参照 `actio:d13b8527-2ce5-423a-8f12-edfb115dab39`（CC-AL-INV-15〜17）。

UX-CC-W1/W2/W4/W5（UX-CC-S2/S5/S6）。担当者が登録済みのプロジェクトまたはカテゴリを ON にすると、Cc が未着手の仕事を優先度と作成順で点検する。着手可能な仕事は枠があれば自動で払い出す。要件の回答が要るときは Discord にカードが届き、その間も他の仕事が進む。翌朝には委託・保留・実装済み判定・失敗の一覧を houkoku で確認できる。

**点検**は要件と既存実装の照合。**保留**は要件の回答待ち。**払い出し**は既存の委託キューへの受付。Actio は仕事の内容・状態とカテゴリの一覧、委託は run と実行枠、Revisor は PR の審査を所有する。オートループはプロジェクトとカテゴリの ON/OFF、点検と確認の結果、払い出し相関 ID、日報配達を所有する。

| 不変条件 | 内容 |
|---|---|
| CC-AL-INV-01 | 有効範囲内の pending のみ。urgent/critical/high、medium、low、未設定の順で、同順位は Actio の作成時刻が古い順 |
| CC-AL-INV-02 | オートループの予約と実行は合わせて既定 3 枠まで。実行開始は委託キューの全体上限にも従う |
| CC-AL-INV-03 | 要件と既存実装を点検し、実装済みはソース等の根拠とともに知らせ、人間が Actio の完了を判断する |
| CC-AL-INV-04 | 要件や完了条件に不明点があっても質問で止めない。タスクの文面だけで最も妥当な解釈を選び、置いた仮定を点検結果の理由に残して着手する（neco 2026-12-02）。Praeforma・Anatomia・リポジトリの照合資料が取れないときも同じで、実装済みの判定だけは根拠が無ければ出さない。既に回答待ちの行は従来どおり回答後に再点検する。着手可能な仕事は対象と枠の条件を満たせば重さや優先度にかかわらず払い出す |
| CC-AL-INV-05 | 受付前に相関 ID を保存し、不明な受付を委託台帳と照合する。OFF または停止で新規の払い出しを止め、既存受付の結果は引き続き回収する |
| CC-AL-INV-06 | 業務日は 4:00 JST 区切り。締めた日を 1 投稿にまとめ、日付を配送の相関に使う。結果不明は Discord の投稿を照合する |
| CC-AL-INV-07 | API・Web・Discord は同じ永続設定を使う。新規プロジェクトは既定 OFF。実装委託は Revisor 提出までの許可で動く |
| CC-AL-INV-08 | 登録済みで Actio 連携済みのプロジェクトを対象とし、プロジェクトまたはいずれかのカテゴリが ON なら払い出せる。ラベルは Actio と同じカンマ区切りと trim で比較し、カテゴリは初期状態で OFF |
| CC-AL-INV-09 | 待ち・処理中・人の返事待ち・実装済み判定の確認待ち・失敗を示す。全体で各タスクを一度、カテゴリ別では各ラベルにつき一度数える。完了は集計しない |
| CC-AL-INV-10 | 状況取得は Actio の応答を待たず、1 秒以内に応答する。キャッシュ取得中や更新失敗時は状態を表示し、最新値と区別する |
| CC-AL-INV-11 | スタンピードモード（neco 2026-12-03）。ON の間は Actio 連携済みの全プロジェクトを対象とし、プロジェクト・カテゴリの ON/OFF に関係なく未着手・未割当のタスクを Actio の作成時刻が新しい順に払い出す（優先度は見ない。作成時刻が読めないものは最後、同時刻は参照順）。予約と実行は合わせて 5 枠で、委託キューの全体上限にも従う。点検・質問・実装済み判定の扱いは通常と同じ。OFF で新規の払い出しは通常の対象・順序・枠へ戻り、受付済みの結果は引き続き回収する。設定は API・Web・Discord で同じ永続値を使い、既定は OFF |
| CC-AL-INV-12 | スタンピード ON では実行枠が埋まっていても、新しい順に未点検の候補を最大 5 件先に点検する。不可逆な操作、データ削除・移行、費用・外部公開、秘密情報・資格情報、人だけが決められる製品判断を要する仕事は本社の管理職に質問し、判断待ちは同時に最大 5 件とする。質問枠が埋まった候補も保留し、他の仕事は進める。要件詳細の曖昧さは CC-AL-INV-04 に従う。回答を元の要件版と照合し、日時付きの「人間の判断」を Actio で確認できてから再選定する |
| CC-AL-INV-13 | スタンピード ON では、auto-loop が払い出した子の確認待ち・コマンド実行の観測と進捗を照合する。30 分進まなければ既存経路で停止し、作業内容・理由・ブランチ・worktree・PR・未コミットの有無を Actio に記録する。停止と記録を確認した時点で枠を解放し、打ち切りを状況と日報に示す。同じ仕事を自動再払い出しせず、作業ファイルを保持する |
| CC-AL-INV-14 | 状況には保存値と並べて実効値 (いま巡回しているか) と止まっている理由を返し、Web は実効が OFF なら OFF と理由を出す。理由は個人契約で無人の巡回を動かさないこと (組織キーで巡回する経路 F11 が無い)、組織キー予算の「Cc 自身」の枠・本社・組織の段で起動を始められないこと、予算を確かめられないこと、巡回が動いていないこと。文に金額を書かない。書き込みは管理トークンを求める ([組織キー予算](org-key-budget.md) §7.5、持ち主の判断 D9) |
| CC-AL-INV-15 | 4:00 JST で締めた業務日の Revisor マージを対象リポジトリごとにまとめる。オートループ・人・他の委託が出した PR を取り込み、期限付きテスト自身の作成・削除 PR は除く。変更を要約して回帰テストを作成し検証する依頼を、承認待ちなしで既存の枠と委託キューに一件出す |
| CC-AL-INV-16 | 作成 PR のマージを確認し、リポジトリ・テストのパス・元の PR と分かる範囲の Actio 参照・作成業務日・期限を記録する。対象テストを業務日ごとに一度実行し、成功・失敗・結果未確認を houkoku の日報に載せる。検出した回帰の不具合は同じ日次テストにつき一件だけ Actio に登録する |
| CC-AL-INV-17 | 実行回数または期間（各既定 7）に達したら、直近の実行が成功したテストの削除を委託し、削除 PR のマージを日報と台帳に残す。失敗または結果不明のテストは保留して日報に載せる。OFF の間も作成済みテストの日次実行・削除・結果照合を続ける。受付やマージが不明な間は既存の相関で照合する |
| CC-AL-INV-18 | タイトルが `[確認]` で始まるタスクは通常・スタンピードとも候補・事前確認・払い出しから除く。詳細を再読したときに確認タスクへ変更済みなら同様に除く。Actio `actio:ebcd8ac2-f83e-4172-bb77-a25efa8a7ef8` |

期限付き回帰テストは UX-CC-W2/W3/W4/W5（UX-CC-S2/S4/S5/S6）に対応する。オートループはテストの台帳と各操作の相関を所有し、委託・審査・不具合はそれぞれ既存の委託台帳・Revisor・Actio に記録する。

対象は有効な Actio 連携リポジトリ。カテゴリで対象を選ぶ場合は、そのカテゴリと照合できる元タスクの PR を集計する。初回は直近の締め済み業務日を取得し、以後は台帳の最終取得日の翌日から順に処理する。枠が空くまでは集計結果を台帳に保持する。作成と削除は Revisor のマージで確定する。作成 PR で追加した専用ファイルの一覧はリポジトリ内のマニフェストで確認する。

管理設定の `delegation.auto_loop_regression_max_days` と `delegation.auto_loop_regression_max_runs` は、作成 PR のマージを確認した時点で台帳に反映する。業務日が変わる前に成功またはアサーション失敗を確認した実行を数える。

担当者は Web 設定でプロジェクトとカテゴリを個別に切り替え、再読み込み後も設定と現在の件数を確認できる。表示には使用枠・上限と日報の予定（4:00 JST）が含まれる。待ちは有効範囲内で未着手かつ担当未割当のタスク。処理中と失敗は設定変更後も追跡し、人の確認待ちは Actio 上で閉じられるまで表示する。カテゴリが Actio の一覧から消えても保存済みの ON は表示し、解除できる。既存のプロジェクト設定はそのまま利用でき、カテゴリ設定は独立したテーブルで保持する。

点検では複数リポジトリ、新機能、設計判断のいずれかがあれば重いと分類する。着手可能なら自動で払い出し、要件が不明なら予算や優先度にかかわらず回答を待つ。

旧仕様で承認待ちに入った仕事は、次回以降の点検周期で対象・未割当・枠の条件を満たしたときに処理する。Actio の版が同じなら前回の点検結果を使い、版が変わっていれば再点検する。既存の承認カードへの回答は払い出しに使わず、既に保留と確定した仕事は同じ版の間は保留を維持する。

復旧は同じデータベースで再開する。プロジェクトを OFF にして新規取得を止めても、保留・受付・日報の記録は保持する。Actio タスク本文を自動でローカル PR に転記しない。

事前確認の版と質問 ID、停止を始めた run と作業状態はオートループの台帳に残す。「見送り」の回答も Actio に記録して同じ版の着手を保留する。回答と停止記録はそれぞれ質問・run の相関で照合し、Actio で同じ記録を確認できれば再追記しない。停止結果が不明な間は既存の停止状態を再照合し、枠を保持する。モードを OFF にすると新規の事前点検と停止判定を止め、受付済みの結果は回収する。

Discord では本社の管理職が `/auto-loop enabled:<true|false>` に `project:<code>`、`category:<label>`、`mode:stampede` のどれか一つを指定する。Web では設定の「オートループ」を使い、全体の欄でスタンピードモードを切り替える。管理 API は `GET /v1/admin/auto-loop`（`stampede` と現在の枠を含む）と `PUT /v1/admin/auto-loop/:code`、ラベルを JSON 本文に含める `PUT /v1/admin/auto-loop/categories/toggle`、`{ "enabled": boolean }` を受ける `PUT /v1/admin/auto-loop/mode/stampede` を提供する。着手前の質問と既存実装の根拠は本社の houkoku に届け、質問カードの回答は本社の管理職が行う。

Praeforma と Anatomia は既存のサービスカタログに従って読み取る。点検では分析結果から対象メインの追跡済みコードを読み、使用した版とファイル位置を実装済み判定に付ける。資料が足りなければ質問して保留する。Discord に結果が残ったか不明な場合は、配達先と試行時刻から履歴を照合する。試行を含む範囲まで照合できた場合に再送を許し、履歴を確認できない間は同じ配達を繰り返さない。

## 実装と検証の対応

| 不変条件 | 実装の境界 | Revisor の登録テスト |
|---|---|---|
| CC-AL-INV-01/02/05 | `src/auto-loop/policy.ts` の選定と枠判定、`tick.ts` の払い出し、`scheduler.ts` の実行と停止 | `tick.test.ts`、`scheduler.test.ts` |
| CC-AL-INV-03/04 | `src/auto-loop/inspection.ts` の根拠確認、`inspection-git.ts` の追跡済みソース読取、`inspection-evidence.ts` の引用、`human-gate.ts` の回答判定、`src/discord/auto-loop.ts` の回答受付 | `inspection.test.ts`、`tick.test.ts`、`src/discord/auto-loop.test.ts` |
| CC-AL-INV-06 | `src/auto-loop/policy.ts` の業務日判定と `delivery.ts` の配達判断 | `delivery.test.ts` |
| CC-AL-INV-07 | `src/auto-loop/repository.ts` の設定保存、`src/api/auto-loop.ts`、Discord コマンド、Web 設定画面 | `src/api/auto-loop.test.ts`、`src/discord/auto-loop.test.ts`、`web/src/pages/settings/sections/AutoLoopSection.test.tsx` |
| CC-AL-INV-08 | `scope-policy.ts` の対象判定と既存の Actio プロジェクト連携・参照 API | `tick.test.ts`、`src/taskflow/actio-categories.test.ts`、`src/taskflow/actio-store.test.ts` |
| CC-AL-INV-09/10 | `status-policy.ts` の集計、Actio のスナップショット、管理 API、Web 設定画面 | `status-policy.test.ts`、`src/api/auto-loop.test.ts`、`web/src/pages/settings/sections/AutoLoopSection.test.tsx` |
| CC-AL-INV-11 | `src/auto-loop/stampede-policy.ts` の順序と枠、`repository.ts` のモード保存と対象判定、`tick.ts` の対象プロジェクトと順序の切替、`bootstrap/auto-loop.ts` の枠、管理 API・Discord コマンド・Web 設定画面 | `stampede-policy.test.ts`、`tick.test.ts`、`status-policy.test.ts`、`src/api/auto-loop.test.ts`、`src/discord/auto-loop.test.ts`、`web/src/pages/settings/sections/AutoLoopSection.test.tsx` |
| CC-AL-INV-12 | `stampede-confirmation.ts` の事前点検と Actio 照合、既存の本社管理職の質問経路 | `tick.test.ts`、`src/taskflow/actio-task-client-runs.test.ts` |
| CC-AL-INV-13 | `stampede-cutoff.ts` の状態遷移、セッション観測と既存終了経路、管理 API・Web・日報 | `session-blocker-observation.test.ts`、`stampede-cutoff.test.ts`、`status-policy.test.ts` |
| CC-AL-INV-14 | `src/auto-loop/effective-state.ts` の理由の判定、`bootstrap/auto-loop.ts` の巡回の状態、`src/org-budget/self-launch-check.ts` の予算の判定、管理 API・Discord コマンド・Web 設定画面 | `src/auto-loop/effective-state.test.ts`、`src/org-budget/self-launch-check.test.ts`、`src/api/auto-loop.test.ts`、`src/discord/auto-loop.test.ts`、`web/src/pages/settings/sections/AutoLoopEffectiveState.test.tsx` |
| CC-AL-INV-15〜17 | `regression-maintenance.ts` の日次処理と照合、`regression-policy.ts` の業務日と寿命、`regression-repository.ts` の台帳、`src/bootstrap/auto-loop-regressions.ts` の Revisor・委託連携 | `regression-maintenance.test.ts`、`src/bootstrap/auto-loop-regressions.test.ts` |

`cc.acceptance.json` は実装とテストの対応を示し、`.augur/tests.jsonl` の `auto-loop` 登録は Revisor の動作ブロックを選定する。既存の Augur 台帳と Vitest ランナーを再利用することで、レビューでも開発時と同じテストを選べる。台帳登録と設定レジストリの修正にはデータ移行がなく、必要なら修正コミットの取り消しで復旧できる。

点検の単体テストは、Git の代わりに固定した main の版と追跡済みソースを渡す。版を指定した読取要求、引用位置、空または未取得のソースを実装済みの根拠にできないことを確認する。
