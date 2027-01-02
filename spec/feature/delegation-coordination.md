---
type: feature
title: "Delegation coordination API"
description: "Parent-child delegation run coordination: parent_session_id/child_session_id linkage, child status updates, parent-to-child inject, parent filtered run listing, invoke overrides, spawn env propagation, and Discord mirroring through the parent session channel."
service: concordia
domain: runtime-orchestration
tags:
  - delegation
  - sqlite
  - rest-api
  - session-coordination
  - injection
  - discord
  - spawn
  - lifecycle
status: implemented
related:
  - feature/delegation.md
  - feature/discord-ui.md
  - feature/task-workflow.md
  - setup/spawn.md
updated: 2026-09-07
---

# Delegation 協働管理 — 親↔子 API + Status/Inject + Discord 挙動

> 所属ドメイン: [`runtime-orchestration`](../domains/runtime-orchestration.domain.json)

親 (active セッション) が delegation で投げた子タスクを、Cc を介して監視・制御する。
既存の delegation 基盤 (テンプレ / run / spawn / 「外注」欄 / metadata.delegation_run_id)
の上に、親子リンク・状態更新・inject・Discord 挙動を足す。

> Status: 設計確定 (実装は別セッション)。設計判断が要った点は本文に「設計判断」として明記。

## 1. 親子リンク

`delegation_runs` に 2 列追加 (migration):
- `parent_session_id` — invoke を呼んだ active セッション。
- `child_session_id` — spawn された子が register 時に自分の `delegation_run_id` で claim して紐付く。

これで `run ↔ 親 ↔ 子` が双方向に引ける。

## 2. テンプレとモデル上書き

役割別 base テンプレ (既存を流用/整理):
- **調査** → Sonnet 5 (`claude-sonnet-*-impl` 系)
- **実装** → Codex 5.5 (`codex-5-5`)
- **設計・レビュー等の高度処理** → Fable 5 / Sonnet 5
  (codex/GPT 系で起動中に設計する時はこちらへ振る)

invoke で **各パラメータをモデル含め上書き可**:
- `POST /v1/delegation/invoke` に `overrides: { model?, provider?, reasoning_effort? }` を追加。
  未指定はテンプレ既定。
- 設計判断: モデル呼称は Fable 5 / Sonnet 5。 起動側の「GPT54」は codex GPT-5.4 系を指す
  (正確な model id は実装時に codex-cli の対応表で確定)。

## 3. 状態ライフサイクル + Status API 【未実装】

- invoke → run=`spawned` → 子 register で `child_session_id` 紐付け → run=`running`。
- **子 → 親 ステータス更新** (新規・必須):
  `POST /v1/delegation/runs/:id/status { status: "running"|"completed"|"failed", detail?, result? }`
  - `completed` / `failed` で run を更新し、 **親セッションへ inject 通知**する (§5 の通り Discord にも投稿)。
  - 失敗も同 API で `failed` を送る (黙って終わらせない)。
- **親が監視**: `GET /v1/delegation/runs?parent_session=<id>` (状態一覧) / `GET /v1/delegation/runs/:id`。

## 4. 親 → 子 Inject (追加タスク)

- `POST /v1/delegation/runs/:id/inject { text }` → run.child_session_id の `session.inject` に中継。
- 子は委託 context の指示で追加 inject を受理して継続する (§7)。

## 5. Discord 挙動

- delegation spawn は **Discord セッションチャンネルを生成しない**。WebUI「外注」カテゴリにのみ出す。
- 子で**権限承認・確認が必要**なものは、直接 Discord ではなく **親セッション経由**でやりとりする
  (子→run→親へ要求を中継、親が回答を子へ inject)。専用 API は 2027-01-02 (項目9) に追加した:
  - `POST /v1/delegation/runs/:id/approval` `{question, options?, request_id?}` — 子が承認を要求。
    pending question 基盤 (`plan_approval`) に親一次受けで載せ、親へだけ inject する。
    `request_id` 再送は重複作成せず、内容違いは 409。返却 `201 {approval_id, status: "pending_parent"}`。
  - `POST /v1/delegation/runs/:id/approval/:qid/decision`
    `{parent_session_id, decision: "approve" | "reject" | "escalate", note?}` — 決められるのは親だけ
    (子自身・別セッションは 403)。approve / reject は回答として確定し子へ `question.answered` を届ける。
    escalate は元の行のまま人間へ上げる (§5.1 と同じ経路)。確定済みへの再決定は 409 で確定内容を返す。
  - `GET /v1/delegation/runs/:id/approval/:qid` — 状態照会 (`pending_parent` / `approved` / `rejected` /
    `escalated_to_human` / `closed`)。別 run の承認は 404。
  - `parent_session_id` の照合は既存 delegation API と同じ loopback 信頼境界の中の名乗り確認であり、
    強い認証ではない (権限を広げたものではない)。
### 5.1 委託子の質問は親が一次受けする

**Requirement ID: `SPEC-DELEGATION-QUESTION-PARENT-FIRST`**

実装: `src/control/question-escalation.ts`, `src/api/sessions/qa.ts`,
`src/db/discord-repo.ts`, `src/delegation/coordination.ts`,
`src/discord/channel-directory.ts`

委託子セッションの質問 (`POST /v1/sessions/:id/pending-question`) は、 run が解決できる
間は **親 (委託元) にだけ配信し、 人間へは配信しない**。 親と人間へ同時配信すると先に
答えた方が確定し、 「委託元として回答してください」というリレーに従った親が
`already_answered` で弾かれる (委託の自律性が壊れる)。

- 行に `parent_session_id` を持たせ、 非 null = 人間未配信の印とする。 人間向けの
  `question.posted` は親がいない質問に対してのみ発火する。
- 親が裁けないときは `POST /v1/sessions/:id/escalate-question { question_id, note? }` で
  **元の question 行のまま**人間へ配信し直す。 ask マーカーで聞き直させない
  (子の質問と人間の回答が別 id になり結び付かないため)。 `note` は人間向け本文に足す。
- 二重配信は `escalated_at` の条件付き UPDATE (未回答 かつ 未エスカレーション) で防ぐ。
  明示エスカレーションと自動エスカレーションが競合してもカードは 1 枚に収束する。
- **親が裁かないまま放置された質問は猶予後に自動で人間へ上げる。** これが無いと親が
  落ちている / リレーを読んでいない場合に委託が無言で止まる。 猶予は
  `CONCORDIA_PARENT_QUESTION_ESCALATION_SEC` (既定 300 秒)、 `0` 以下で自動
  エスカレーション無効。 無効時はリレー本文でもそう案内する (待てば上がると誤解させない)。
- エスカレーション時は元の `multi_select` を保つ。 落とすと子が求めた形の回答を人間が
  返せない。
- `already_answered` (409) では確定内容 (`answered_at` / `answer_index` / `answer_text`) も
  返す。 親が「自分の回答が採用されなかった」と「別の答えで既に確定していた」を
  切り分けられるようにするため。

- 子は **Cc からの Inject を受理**する。
- **Cc 発の Inject メッセージは Discord にも手投稿する** (status 通知・追加タスク inject 等の
  Cc 起源メッセージを Discord 上でも可視化)。
  - 設計判断: 投稿先は対象セッションの session channel。子 (channel を持たない外注) 宛は
    **親の session channel にミラー投稿**する (人間が親スレッド上で協働を追える)。

## 6. 並列タスク / 実行キュー

- §2 の invoke を並列に複数投げる。各 run は §3/§4 で独立追跡。
- **同時実行上限 (キュー)**: 無制限に spawn すると Concordia ホストのリソースが枯れるため、
  同時に走る run の数に上限を設ける (既定 4、 `0` で無制限 = キュー無効)。
  上限は AdminState (`admin.delegation_max_concurrency`) に永続化し、
  `GET/PATCH /v1/delegation/queue` で参照・変更する (引き上げ時はその場で払い出す)。
  - 上限超過の invoke は **spawn せず `status='queued'`** で待つ。 render 済みプロンプトは
    run 行に持ち、 起動入力一式は `queue_payload_json` に退避する。
  - **副作用 (worktree 作成 / prompt file 書き出し) は起動時まで遅延**する。 待たせている間に
    worktree だけ生えている中途半端な状態を作らないため。
  - 払い出しは **FIFO** (`created_at`、 同一 ms は挿入順)。 契機は ①子の完了報告
    (`POST /runs/:id/status` が terminal) ②20 秒ごとの定期 drain ③起動時 (再起動を跨いで
    queued のまま残った run を拾い直す)。
  - 払い出しは DB transaction 内で `queued → launching` を claim し、`queue_owner`、
    `queue_lease_until`、単調増加する `queue_fencing_token` を記録する。同じ transaction で
    `delegation_outbox` に `launch` intent を作るため、process 内の drain flag は所有権の
    正本ではない。lease 失効後の再 claim は fencing token を増やし、旧 worker の完了更新を拒否する。
  - 状態機械は `queued → launching → spawned → running → completed|failed`。spawn 失敗は
    `launching → spawn_failed`。outbox は結果のCAS更新と同時に `delivered` へ進む。
  - 適用範囲は **全 invoke 経路** (Discord 窓口 / Web UI / 朝スケジューラ / MCP)。
    `spawn:false` (render のみ) はキューを通らない。
  - worker の終了時は新しい claim と status-event 起点の drain を先に止め、進行中の
    drain/spawn と結果永続化を待ってから lease と DB を閉じる (`UX-CC-W5`, `CC-INV-07`)。
    定期 drain の timer は standalone worker を生存させる runtime resource として所有する。
- **スロットの数え方 (stale 扱い)**: 子が status を報告せずに死ぬと run は `running` のまま
  残る。 これをそのまま数えるとキューが二度と流れないので、 次の run は active から外す:
  - 子セッションが紐付いていて、 そのセッションが既に active でない
  - 紐付いた子セッションが無いまま TTL (既定 6h) を超えた

  この判定はキュー側 (`DelegationQueue`) だけが行い、 claim (`queued → launching`) の上限
  チェックもその結果を受け取る。 claim が status を生に数えると 死んだ run が枠を占有し続け、
  queued が二度と払い出されない。 逆に、 その drain パスで払い出した run は TTL 起点
  (`created_at`) が古くても stale 扱いにしない (長く待った run が spawn 直後に stale とみなされ、
  上限を素通りするのを防ぐ)。 ただし数える母集合は active な status のままなので、 払い出し
  直後に `spawn_failed` / 完了へ倒れた run は同じパスで枠を返す。

  外すのは **スロット計上のみ**で、 status は書き換えない。 「本当に失敗したのか報告を
  怠っただけか」 を Concordia は判別できず、 勝手に `failed` へ倒すと監査ログに嘘が残るため。
- **run は完了しても消さない**。 `delegation_runs` は purge 対象外 (セッションは `purgeStale`
  で消えるが、 外注の履歴 = 誰に何をいつ委託したか は残す)。 Web UI は 進行中 / 完了・履歴 を
  分けて表示する。
- 任意 (将来): `POST /v1/delegation/invoke-batch { items: [...] }`。

## 7. 子エージェントへの instruction (persona-context 追記)

委託 context (`src/delegation/persona-context.ts`) に:
- 「作業が **完了 / 失敗したら必ず** `POST /v1/delegation/runs/:id/status` を呼ぶ」
  (run id は spawn env `CONCORDIA_DELEGATION_RUN_ID` で渡す)。
- 「承認が要るときは Discord でなく **親へ** 要求する」(status/inject 経由)。
- 「追加 inject を受けたら継続する」。
- 併せて既存の「終わったらコミットする」(#279) と整合させる。

## 8. 実装スコープ (別セッション)

1. schema: `delegation_runs` に parent/child_session_id 追加 + migration。
2. child register で `delegation_run_id` → `child_session_id` claim。
3. `POST /runs/:id/status` / `POST /runs/:id/inject` / `GET /runs?parent_session=` 実装。
4. 親通知 + Cc inject の Discord ミラー投稿 (egress 経路)。
5. invoke `overrides` (model/provider/effort)。
6. spawn env に run id / parent。
7. persona-context 追記。
8. delegation spawn の Discord channel 生成抑止 (外注のみ)。
9. テスト (status/inject/link の純関数 + API) + spec-index。

## 未解決 (実装前に最終確認)

- 「GPT54」の正確な model id。
- Cc inject ミラーの投稿トーン/整形 (システムメッセージ体裁)。
