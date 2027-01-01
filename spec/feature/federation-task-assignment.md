---
id: SPEC-FED-TASK-ASSIGN
type: feature
title: 連合タスクの配布・受領・復旧（C++）
service: concordia
domain: federation
status: draft
---

# 連合タスクの配布・受領・復旧

[利用者の目的](../ux/product.md) は、担当者と進捗を把握し、結果が分からない作業を二重に開始せずに判断できること。ここでは [連合リンク](federation-link.md) 上のタスクを扱う。親が配布台帳を管理し、ランナーが引き受けた作業の結果を返す。

## 誰に配るか

- CC-TASK-INV-02　組織専用ランナーには組織キー契約、個人ランナーには個人契約を要求する。専用拠点の指定は管制側の `CONCORDIA_FEDERATION_DEDICATED_RUNNERS` から読む。指定だけでは実行を許可しない。
- CC-TASK-INV-06　未信頼入力は組織専用に限定する。個人情報を個人ランナーへ配る場合はデータの承認も必要。接続状況、空き、契約、プロバイダー、プロジェクト、データ区分の上限を照合し、条件を満たす候補がなければ待機する。
- 専用という区分は物理的な同居を要求しない。旧案 #10 の親による推論ランナーの起動を前提にしない。[親・子の責務](../architecture/parent-worker-authority.md) に従い、親は推論せず、LLM セッションの実状態は Nexus が管理する。

## 登録と照会

| 操作 | 条件と応答 |
|---|---|
| POST `/v1/federation/tasks` | 人による操作の検証を通す。必須は project、provider、data_class、untrusted_input、brief。stage は review が既定、work も指定できる。approval は personal-data の場合だけ指定できる。登録は 201。入力不正は 400。 |
| GET `/v1/federation/tasks` | tasks と runners を返す。 |
| GET `/v1/federation/tasks/{id}` | task と runners を返す。待ち行列にある間は配れない理由を確認できる。 |

各操作でアクセス権を検査する。転送された要求は同一ホストから届いても直接のローカル要求として信頼しない。台帳未接続は 503。表示用データには依頼本文や承認の回答文・回答者名を含めない。承認の表示は cardId と scope に限定する。

## 受領と障害復旧

1. CC-TASK-S1　ランナーの task-claim に対し、管制は task-assign で貸し出す。空の割当もある。精査が proceed なら作業段階として配り直す。貸出の延長には task-heartbeat と task-lease を使う。
2. 精査の task-verdict と作業の task-result を区別する。管制は貸出先と割当 ID を照合する。task-result-ack は受領判定を表す。保存できなければ受領済みと答えない。
3. 未達が確定した場合や辞退は上限内で再配布できる。受領後に応答が途絶えた場合は、無条件に別のランナーへ渡さない。永続台帳の復元時は元の貸出先の再接続を貸出一回分待つ。戻らなければ結果不明として人へ返す。完了・失敗・人による取消を推定しない。
4. 積んだ側が取り下げられるのは、誰も始めていない待ちの作業だけ。1 度も貸し出していない物、送れずに戻った物、最後の相手が断った物がこれに当たる。渡った後の物は、終わるまで外せない。

ワークフローから外のエージェントに文で頼む段は、この台帳に作業段階で積む。渡す文と返す文の約束は [本物の運営エンジンで動かす](ana-workflow-live.md) §10。

## 実装と検査の境界

旧 #5・#7 の移植経緯は [移植計画の決定19](../plan/2026-12-14-cpp-rewrite.md) を参照。C++ の判断と永続化は [配布条件](../../native/src/federation/task_policy.cpp)、[台帳](../../native/src/federation/task_ledger.cpp)、[保存](../../native/src/federation/task_store.cpp)、[HTTP](../../native/src/http/routes.cpp) を照合する。

連合 v1 の割当 ID と [セッション実行台帳](session-runs.md) の requestId は別管理。[子の管理接続](worker-gate.md) の Bearer を連合の権限や実行資格に流用しない。#12 の設計レビューや #22 の旧 API 一覧を参照する際は対象版を固定し、現行ルートと認可を再確認する。

CMake でテストをビルドした後、次の三群で配布条件、切断・復旧、通信フレームを検査する。実プロバイダー接続は別に検収する。

```sh
ctest --test-dir build/native -R '^concordia\.federation_(policy|ledger|protocol)$' --no-tests=error --output-on-failure
```
