---
type: feature
title: "タスクの配布 (管制 → ランナー)"
description: "管制は LLM を動かさず、組織キーで動かすタスクを接続中のランナーへ貸し出す。ランナーが精査と作業を行い、結果を貸出の持ち主として返す。フレーム定義と判断の純関数まで (配線は後続)。"
service: concordia
domain: federation
tags:
  - federation
  - task-assignment
  - runner
status: draft
related:
  - ./federation-link.md
  - ../plan/2026-12-05-distributed-execution-design.md
  - ../ux/product.md
updated: 2026-12-09
---

# タスクの配布 (管制 → ランナー) {#SPEC-FED-TASK-ASSIGN}

> 所属ドメイン: [`federation`](../domains/federation.domain.json)
> 状態: draft (LLM 作成)。 本書の範囲はフレームと判断の純関数まで。 管制の台帳・listener の配線、
> ランナーの実行器、 Cernere による接続の認証は後続の変更で入る。

## 用語

| 用語 | 意味 | 実装での名前 |
|---|---|---|
| 管制 | タスクを受け付け、精査の結果と規則で配る側。 自分では LLM を動かさない | 本社 (hq) |
| ランナー | 管制に接続してタスクを受け取り、精査と作業を行う側。 複数の管制に接続できる | 拠点 (site) |
| 貸出 (lease) | 1 つのタスクを 1 つのランナーに期限付きで任せること。 `assignment_id` で識別する | `AssignmentRecord` |
| 組織キー | 管制 (組織) の API キー。 配るタスクはこれで動かす | `contract: "org-key"` |
| 未信頼の入力 | 組織外の依頼者が書いた本文 | `untrusted_input` |

## 価値とシナリオ

| 価値 ID | このフィーチャーでの意味 |
|---|---|
| UX-CC-W5 | ランナーが落ちても、貸出の期限が切れたタスクは別のランナーへ回り、所有権を失ったランナーは結果を書き込めない |
| UX-CC-W2 | 結果の再送や重複した受け取りで、同じタスクが二重に完了・二重に配られない |
| UX-CC-W1 | 組織キーを持たないランナーや、扱えないデータ区分・プロジェクトのランナーにタスクが渡らない |

| シナリオ | 流れ | 失敗からの回復 |
|---|---|---|
| CC-TASK-S1 配布 | ランナーが `task-claim` で空きと能力を申告 → 管制が規則で選び `task-assign` で貸し出す → ランナーが自分の設定で確かめ直してから着手 | 該当するランナーが無ければタスクは待ち行列に残る。 ランナーが断れば (`declined`) 待ち行列へ戻る |
| CC-TASK-S2 精査 | 精査の段 (`stage: "review"`) をランナーの LLM が行い `task-verdict` を返す → 管制は値だけを見て規則で次を決める (proceed なら作業の段へ、 already-done / needs-human / reject は終わり) | 期限内に返らなければ期限切れとして配り直す |
| CC-TASK-S3 作業と延長 | ランナーが作業中に `task-heartbeat` を送る → 管制は持ち主・期限内なら延ばし `task-lease` で返す (打ち切りは null) | 打ち切られたランナーは作業を止め、結果を送らない |
| CC-TASK-S4 結果 | ランナーが `task-result` を返す → 管制は持ち主・期限内のときだけ受け付け `task-result-ack` で返す | 再送は重複として受け付け台帳を変えない。 期限切れ・別の貸出の結果は受け付けない |

## 不変条件

| ID | 内容 | 守る場所 |
|---|---|---|
| CC-TASK-INV-01 | 管制の配布の判断は表引き・数値比較・状態遷移だけで、 LLM を呼ばない | `src/federation/task-assignment-policy.ts` (純関数のみ) |
| CC-TASK-INV-02 | 配るタスクは組織キーで動かすものだけ。 フレームの `contract` は `org-key` 以外を受け付けない。 ランナーは管制の判定を信用せず、組織キー以外・キー未保持のタスクを断る (個人契約へ落とさない) | `TASK_CONTRACTS`、 `protocol.ts` の zod。 ランナー側は下の「ランナーが守る規則」 |
| CC-TASK-INV-03 | 1 つのタスクに有効な貸出は 1 つだけ。 延長と結果の受け付けは、 期限内の貸出の持ち主 (`assignment_id` と `runnerId` が一致) からだけ | `grantLease` / `renewLease` / `decideResult` |
| CC-TASK-INV-04 | 受け付け済みの結果の再送は重複として受け付け、 台帳を変えない (CC-INV-03) | `decideResult` の `settled` |
| CC-TASK-INV-05 | 期限切れの貸出は待ち行列へ戻り、 配った回数が上限 (`TASK_MAX_ATTEMPTS`) に達したら失敗にする。 期限切れの貸出の結果は受け付けない (CC-INV-07) | `expireLease` / `decideResult` |
| CC-TASK-INV-06 | 未信頼の入力を含むタスクは組織が置く専用ランナー (`org-dedicated`) にだけ渡す。 管制とランナーの両側で確かめる | `runnerIneligibility` とランナー側の規則 |
| CC-TASK-INV-07 | タスクのデータ区分がランナーの上限を超えるときは渡さない。 管制とランナーの両側で確かめる | 同上 |
| CC-TASK-INV-08 | ランナーの選び方は決定的: 引き受け中の件数が少ない順、 同じなら `runnerId` の昇順 | `selectRunner` |

## フレーム (wire protocol v1 に追加)

| 方向 | type | 主な中身 |
|---|---|---|
| ランナー → 管制 | `task-claim` | `request_id`, `capacity` (0〜32), `capabilities` (`runner_kind`, `providers`, `projects`, `contracts`, `data_class_max`)。 キーそのものは送らない |
| 管制 → ランナー | `task-assign` | `request_id`, `assignments[]` (`assignment_id`, `task_id`, `lease_expires_at`, `contract`, `stage`, `project`, `provider`, `data_class`, `untrusted_input`, `brief` ≤ 8000 字) |
| ランナー → 管制 | `task-heartbeat` | `assignment_ids[]` |
| 管制 → ランナー | `task-lease` | `leases[]` (`assignment_id`, `lease_expires_at` または null) |
| ランナー → 管制 | `task-verdict` | `assignment_id`, `verdict` (proceed / already-done / needs-human / reject), `reason` |
| ランナー → 管制 | `task-result` | `assignment_id`, `outcome` (done / failed / declined), `summary`, `result_url?`, `usage?` |
| 管制 → ランナー | `task-result-ack` | `assignment_id`, `accepted`, `reason?` |

古い相手は未知の type として `unknown_type` で弾く (既存の挙動)。 時刻 (`lease_expires_at`) はすべて
ms のエポック。 管制は `task-verdict` にも `task-result-ack` で応える (ランナーは ack まで再送する)。

## 管制の台帳と API

- `src/federation/task-ledger.ts` が台帳 (今はメモリ上。 管制を再起動すると消える)。 listener は認証済みの
  有効な拠点から届いたタスクのフレームだけを台帳へ渡し、 切断を台帳へ伝える。 5 秒ごとに期限切れを見回る。
- 配り方: `task-claim` が届くたびに、 待ち行列のタスクを条件の合うランナーへ配る (作業中の件数が少ない順、
  同じなら runnerId 順)。 配れるものが無ければ空の `task-assign` を返す。 送れなければ貸出を戻し、
  そのランナーを切断扱いにする。
- そのタスクを断った (`declined`) ランナーには同じタスクを配らない。 3 回失敗したら `failed`。
- 精査の `proceed` を受けたら試行回数を 0 に戻し、 `stage` を `work` にして待ち行列へ戻す。
- `org-dedicated` を名乗っても、 管制が専用ランナーとして登録していなければ個人ランナーとして扱う。
  登録は `CONCORDIA_FEDERATION_DEDICATED_RUNNERS` (拠点 ID のカンマ区切り)。
- API (`/v1/federation`):
  - `POST /tasks` `{project, provider, data_class, untrusted_input, brief, stage?}` → 201 `{ok, task}`
  - `GET /tasks` → `{tasks, runners}`
  - `GET /tasks/:id` → `{task, runners}` (待ち行列にある間は、 ランナーごとに配れない理由)
  - 台帳が無ければ 503。 応答に本文 (`brief`) は含めない。

## ランナーが守る規則

ランナーは別リポジトリ (LUDIARS/Nexus の `nexus-runner`、 C++) にある。 ランナーは管制の判定を信用せず、
貸出を受け取ったら着手前に次を自分の設定で確かめ、 1 つでも外れたら `task-result` の `declined` で断る。

1. `contract` が `org-key` であること。 それ以外の値は、 管制が何と言っても個人契約へ落とさずに断る。
2. その管制の組織キーを持っていること。
3. `provider` と `project` が自分の許可にあること。
4. `data_class` が自分の上限以下であること。
5. `untrusted_input` が真なら、 自分が組織の専用ランナー (`org-dedicated`) であること。

貸出の延長が null で返ったら作業を止め、 結果を送らない。 `task-result-ack` を受け取れなかったら
同じ結果を再送してよい。

## 境界と復旧

- 状態の持ち主: 貸出の台帳は管制が持つ (今はメモリ上、 後続で DB に置く)。 ランナーは自分が引き受けた
  `assignment_id` だけを持ち、 延長が null で返ったら作業を止める。
- 復旧: ランナーが落ちたら期限切れで配り直す。 管制が落ちたら、 再起動後に期限の過ぎた貸出を
  `expireLease` で待ち行列へ戻す。 ランナーが結果を送った後に応答 (`task-result-ack`) を失った場合は
  同じ結果を再送してよい (重複として受け付けられる)。
- 認証: 接続の認証は既存の事前共有トークンのまま。 Cernere (個人ランナーは端末鍵の OAuth、
  組織ランナーは workload 認証) への置き換えは後続。

## 非目標・未決

- 台帳の永続化、 他人の依頼の疑いがあるタスクでの持ち主の認証 (Cernere) は後続。
- 組織キーの予算 (F18 `org-budget`) との突き合わせは、 ランナーが返す `usage` を使って後続で行う。
