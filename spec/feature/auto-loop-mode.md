---
title: Concordia オートループモード
type: feature
id: CC-AUTO-LOOP
service: concordia
domain: auto-loop
status: draft
---

# オートループモード

Actio 参照 `actio:c6e35b1c-e932-40f5-9724-7078596f8745`

UX-CC-W1/W2/W4/W5。担当者が登録済みのプロジェクトを ON にすると、Cc が未着手の仕事を優先度と作成順で点検する。判断が要るときは Discord にカードが届き、その間も他の仕事が進む。翌朝には委託・保留・実装済み判定・失敗の一覧を houkoku で確認できる。

**点検**は要件と既存実装の照合。**保留**は要件回答または重さの確認待ち。**払い出し**は既存の委託キューへの受付。Actio は仕事の内容と状態、委託は run と実行枠、Revisor は PR の審査を所有する。オートループはプロジェクトの ON/OFF、点検と確認の結果、払い出し相関 ID、日報配達を所有する。

| 不変条件 | 内容 |
|---|---|
| CC-AL-INV-01 | ON の登録プロジェクトの pending のみ。urgent/critical/high、medium、low、未設定の順で、同順位は Actio の作成時刻が古い順 |
| CC-AL-INV-02 | オートループの予約と実行は合わせて既定 3 枠まで。実行開始は委託キューの全体上限にも従う |
| CC-AL-INV-03 | 要件と既存実装を点検し、実装済みはソース等の根拠とともに知らせ、人間が Actio の完了を判断する |
| CC-AL-INV-04 | 要件不明は回答を待つ。medium 以下の重い仕事は人間の承認を待つ。いずれも待機中は枠を使わず、回答後は同じ仕事に戻る |
| CC-AL-INV-05 | 受付前に相関 ID を保存し、不明な受付を委託台帳と照合する。OFF または停止で新規の払い出しを止め、既存受付の結果は引き続き回収する |
| CC-AL-INV-06 | 業務日は 4:00 JST 区切り。締めた日を 1 投稿にまとめ、日付を配送の相関に使う。結果不明は Discord の投稿を照合する |
| CC-AL-INV-07 | API・Web・Discord は同じ永続設定を使う。新規プロジェクトは既定 OFF。実装委託は Revisor 提出までの許可で動く |

複数リポジトリ、新機能、設計判断のいずれかがあれば重い。付与された予算や優先度で要件の確認を省略しない。

復旧は同じデータベースで再開する。プロジェクトを OFF にして新規取得を止めても、保留・受付・日報の記録は保持する。Actio タスク本文を自動でローカル PR に転記しない。

Discord では本社の管理職が `/auto-loop project:<code> enabled:<true|false>` を使う。Web では設定の「オートループ」を使う。管理 API は `GET /v1/admin/auto-loop` と `PUT /v1/admin/auto-loop/:code` を提供する。着手前の質問と既存実装の根拠は本社の houkoku に届け、質問カードの回答は本社の管理職が行う。

Praeforma と Anatomia は既存のサービスカタログに従って読み取る。点検では分析結果から対象メインの追跡済みコードを読み、使用した版とファイル位置を実装済み判定に付ける。資料が足りなければ質問して保留する。Discord に結果が残ったか不明な場合は、配達先と試行時刻から履歴を照合する。試行を含む範囲まで照合できた場合に再送を許し、履歴を確認できない間は同じ配達を繰り返さない。

## 実装と検証の対応

| 不変条件 | 実装の境界 | Revisor の登録テスト |
|---|---|---|
| CC-AL-INV-01/02/05 | `src/auto-loop/policy.ts` の選定と枠判定、`tick.ts` の払い出し、`scheduler.ts` の実行と停止 | `tick.test.ts`、`scheduler.test.ts` |
| CC-AL-INV-03/04 | `src/auto-loop/inspection.ts` の根拠確認、`inspection-git.ts` の追跡済みソース読取、`inspection-evidence.ts` の引用、`human-gate.ts` の回答判定、`src/discord/auto-loop.ts` の回答受付 | `inspection.test.ts`、`tick.test.ts`、`src/discord/auto-loop.test.ts` |
| CC-AL-INV-06 | `src/auto-loop/policy.ts` の業務日判定と `delivery.ts` の配達判断 | `delivery.test.ts` |
| CC-AL-INV-07 | `src/auto-loop/repository.ts` の設定保存、`src/api/auto-loop.ts`、Discord コマンド、Web 設定画面 | `src/api/auto-loop.test.ts`、`src/discord/auto-loop.test.ts`、`web/src/pages/settings/sections/AutoLoopSection.test.tsx` |

`cc.acceptance.json` は実装とテストの対応を示し、`.augur/tests.jsonl` の `auto-loop` 登録は Revisor の動作ブロックを選定する。既存の Augur 台帳と Vitest ランナーを再利用することで、レビューでも開発時と同じテストを選べる。台帳登録と設定レジストリの修正にはデータ移行がなく、必要なら修正コミットの取り消しで復旧できる。

点検の単体テストは、Git の代わりに固定した main の版と追跡済みソースを渡す。版を指定した読取要求、引用位置、空または未取得のソースを実装済みの根拠にできないことを確認する。
