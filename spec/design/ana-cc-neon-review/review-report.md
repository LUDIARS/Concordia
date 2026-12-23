# ANA・Concordia 設計レビュー報告（独立審査）

## 0. 冒頭判定と調査対象の版

### 設計レビュー判定：**差戻し**

> **判定の範囲について**：本判定は **設計・並列計画の審査（G0 着手可否）** に関するものであり、**実装・試験・PR・出版・マージの許可判定とは独立**です。本レビューの審査対象について、セッション起動、対象コード/設定変更、実サービス試験、マージ、外部送信は一切行っていません。

- **差戻しの主因（いずれも G0 阻害）**
  1. **実装正本の三重矛盾（R-01）**：実装指示書 §2 は「`Cc/Nexus/Lictor/Ex` は C++23 実装を正本とし、Node/TS の新規実装・切替・旧版フォールバックを禁止」としているが、基準版 `main` (`82e293a1`) には C++ 実装が存在せず（Node/TS のみ）、別ブランチ `origin/feat/cpp-rewrite` (`49b432d9`) も **C++20** かつ SQLite 直結・in-memory 台帳・P7h 途上でセッション起動/委託系を意図的に除外している。このまま 10 本に配ると全員がベースブランチ・言語・ビルド入口で立ち往生する。
  2. **永続化契約 D18 と Horreum 不在の矛盾（R-02）**：中継改訂案（D18 / `CC-RELAY-INV-19` / 受入 #37）は「Horreum 経由の PostgreSQL/KVS、DB 直結禁止」を必須とするが、上流 `service-relay.md:291` は「Horreum は設計 v0.3 で実装はこれから」と明記し、本レビュー環境でも `LUDIARS/Horreum` は非公開（HTTP 403）で確認不能。さらに現行 Cc の Postgres 移行は SQLite 版 181 相当で停止している。
  3. **AIFormat 共通契約の未採番・未確定（R-03）**：共通 6 操作番号、業務エラー番号、ALPN、port、最大フレーム長、nlohmann_json による厳格 CBOR 重複キー検査、Cernere 失効照会 wire がすべて `planned` / 未採番であり、G0 で W01 が固定版を配布できない。
  4. **三つの反証経路に「契約だけでは決まらない一手」が残存（R-04〜R-06）**：承認消費直後停止からの `prepared` 再検査と提供者側の `approvalId` 独立検証経路の不在、応答消失＋取消時の `execution` 未確定・`STALE_CANCEL` 再承認ループ・欠番先着 `buffered` からの前進規則、Revisor `publish-pending` の `deletePendingPublishRef` 先行と受領証不在・`bypassMerge`/空差分 (`mergeCommitSha === baseSha`) の偽陽性防止が契約上閉じていない。

- **今すぐ並行できる担当（本実装・DB変更・共有ファイル編集を含まない調査・仕様確定のみ）**
  - **司令塔＋W01**：正本ツリー（Node/TS か C++ か）の確定案作成、AIFormat への 6 操作/エラー採番申請書、共通型・状態遷移の厳密スキーマ草稿、`OWNERS.md` 作成。
  - **W07（調査のみ）**：Revisor (`5def65e3`) の `publication` / `bypassMerge` / 空差分 `return baseSha` / `publish-pending` 障害順序の差分整理と追加契約案の作成。
  - **QA（試験設計のみ）**：三つの反証経路と異常系（応答消失・欠番・逆順・二重回答・偽陽性完了）の合成 fixture と独立受入テスト仕様書作成（wire 番号は記号のまま）。
- **止める担当（G0 阻害事項の解消まで着手停止）**
  - **W02〜W07・W10 の全コード実装・DB スキーマ変更・共通型実装**（ベースツリー・言語・永続化先・AIFormat 番号が未確定のため）。
  - **W08・W09 の接続実装**（G0/G1 依存に加え、`LUDIARS/Nexus` 非公開のため対向契約確認不能）。
  - **W01 の wire 実装・正式配布**（AIFormat 正式採番と `approvalId` 検証契約が未確定のため）。

---

### 記録するコミット SHA と基準版・上流差分・区分

| 区分 | リポジトリ / 対象 | フル SHA | 備考・閲覧可否 |
|---|---|---|---|
| **レビュー資料一式** | `LUDIARS/Concordia` (`origin/review/ana-cc-neon-20261223`) | `c1f3debb22aad75ace44f0402423d3af8945c25e` | 親コミットは基準版 `82e293a1`。6 文書追加のみ |
| **基準版 / 現行 `main`** | `LUDIARS/Concordia` (`main`) | `82e293a143497388c091a13be050e479002a5fff` | **現行 `main` は基準版と同一**（進みなし） |
| **参照：C++ 移行ブランチ** | `LUDIARS/Concordia` (`origin/feat/cpp-rewrite`) | `49b432d9b0c07f8dcdc29829800ffbc5edf15582` | `main` との共通祖先 `cae34b21a38346bab8af0576fef6edf3a56c79e7`（`main` +25 / `feat/cpp-rewrite` +44 乖離）。`origin/wip/cpp-p7i` は `027dff9768de908342c0e5b2abbf97c6aa180fee` |
| **照合済み関連リポジトリ** | `AIFormat` / `Revisor` / `Excubitor` / `Actio` / `Lictor` / `Genius` / `Conflux` / `Cernere` | 各 `gap-assessment.ja.md` §7・`protocol` §12 固定版と同一（`2aaddb03` / `5def65e3` / `efcba3ef` / `c9634bea` / `d5495250` / `5d3f5358` / `9f804293` / `d5ad1230`） | 公開・静的コード/仕様を照合済み |
| **閲覧権限なし（確認不能）** | `LUDIARS/Nexus`、`LUDIARS/Horreum` | 取得不可（GitHub API HTTP 403 `Resource not accessible by integration`） | 契約・実装・CI ともに確認不能 |

- **上流 [`spec/design/service-relay.md`](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/spec/design/service-relay.md)（`82e293a1`）と同梱改訂案 [`service-relay.md`](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/service-relay.md)（`c1f3debb`）の主要差分**
  1. D1〜D19 と原文発言は保存。
  2. 上流の「Ex 起動 YAML に `relay:` 併記」「WS/JSON 256 KiB・接続時認証」から、同梱案は「各サービスが `Describe` で自己記述・AIFormat 無圧縮バイナリ＋CBOR・毎要求認証」へ改訂。
  3. 上流 L274–289 の「取消送信後に `cancelled`」を廃止し、§6.10（取消意図・成立・失敗・期限切れ・unknown 分離）と §6.11（フォールバック予算）、§12 受入 #38–48 を追加。
  4. **重要差分**：上流 L291 に明記されていた「**Horreum は設計 v0.3 で、実装はこれから (Horreum の README、2026-12-23 に確認)**」が、同梱案 L218 では「Horreum 側の接続可否と原子的な実行の保証は、対象版で確認する」に書き換えられ、未実装リスクが見えにくくなっている。

- **情報の性質の区別（本報告全体で厳格に分離）**
  - **採用済み規約**：AIFormat `common-identifiers.md`（サービスコードと既存認証種別）、Concordia `excubitor.catalog.yaml`、Revisor `remote-publication.md` / `local-workspace.md`。
  - **本人決定**：`service-relay.md` D1〜D19、Cloud 実装一ワークの完了点（`protocol` §8.5）、Anatomia の `feat/cpp-native` 個別例外。
  - **提案（未採用）**：同梱 `service-relay.md` 改訂部分、`concordia-capability-protocol.ja.md` §2–11（6 操作・型・証跡モデル）、`ANA-Cc-Claude-Cloud-Implementation-Brief.md`（12 セッション構成）、AIFormat `service-transport.md`（`planned`）。
  - **実装（静的確認のみ）**：`82e293a1` の Node/TS 実装（`src/`）、`49b432d9` の C++20 途中実装（`native/`）、`5def65e3` の Revisor 実装。
  - **実測**：本レビューではテスト・稼働試験を未実行。文書記載の外部 CI 証拠（E1 Genius / E2 Lictor）のみ参照し、Concordia / Revisor / Actio は `gap-assessment.ja.md` §7 の通り CI 失敗または未確認であり稼働保証なし。

---

## 1. 最初に反証した三つの経路（手順・順序別トレース）

### 経路 1：人の判断が残るか
**対象シナリオ**：成果物登録（`build.record.register`）を保留 → 元セッション終了 → Cc 再起動 → Web と通知（Discord 等）から同時回答 → 承認消費直後に停止 → 復旧（＋入力・版・権限変更後の古い回答）

| 手順 | 操作・順序（発生順 / 受信順） | 途中の保存内容（永続台帳） | 更新主体 | 拒否理由 / 競合処理 | 再開点 | 最終状態 / 契約で決まらない一手 |
|---|---|---|---|---|---|---|
| 1 | `register` 工程に到達し成果物登録を保留 | `run.status=waiting_person`, `decisionId=d1`, `decisionRev=1`, `taskRevision`, `pin`, `inputHash`, `expiresAt`, `role=reviewer`。カードは出所投影 | Cc（単一 Tx） | — | `d1` 待機 | **【欠損① R-07】** `protocol:205` は承認に `kick` を束縛するが、保留時点で `kick` を先発行するか回答時に発行するか未定義。現行 `card-domain.ts:8-24` にワーク判断の `source_kind` なし |
| 2 | 元セッション終了 | セッション行は `ended`。ワーク帰属の `d1` とカードは `open` 維持 | セッション層（カード破棄巡回は非対象） | — | `d1` 待機 | **【現行反例 R-07】** 現行 `card-discard-policy.ts:43-54` は `SESSIONLESS_JUDGMENT_SOURCES` 以外の `human_judgment` で `session_id` があれば即 `discarded` (`session_inactive`) にする。ワーク判断の `source_kind` を明示分離しないと消失 |
| 3 | Cc 停止 → 再起動 | 永続台帳から `run(waiting_person)` と未解決 `d1` を復元（KVS 消失時は `unknown` から再構築） | Cc（新担当世代に更新後） | 旧担当世代の書込は拒否 | `d1` 再表示 | **【欠損② R-02】** 現行 `feat/cpp-rewrite` の台帳は in-memory で再起動消失。Node/TS 側も Horreum 契約不在 |
| 4a | **同時回答 A（同一人が Web と Discord から同時承認）** | `d1` に対し CAS で先着 1 件のみ `decision=allow`, `approvalId=a1` を消費し、同一 Tx で `kick=k1(status=prepared)` を保存、`run.status=running` | Cc（Web / 通知どちらも同一 UseCase） | 後着は **要規定**（冪等リプレイか `409 already_decided` か） | `k1(prepared)` 送信待ち | **【欠損③ R-07】** 同一人・同一選択の二重押下と、別選択肢（承認 vs 却下）や別人回答の同時到着の応答コード・監査記録規則が未規定。現行 `answer-question.ts:146-175` は DB 更新と `eventBus.emit` が非原子 |
| 4b | **同時回答 B（回答直前に入力・`taskRevision`・権限・期限が変化した後に古いボタンから回答）** | `d1` は未消費のまま（または `superseded` / `expired` に遷移）。`k1` は作成しない | Cc | 対象版不一致 / `inputHash` 不一致 / `FORBIDDEN` / `EXPIRED` | 新 `decisionId=d2` 作成または `blocked` | 現行 `launch-proposals/service.ts:251-312` には `taskRevision` / `inputHash` 検査がない |
| 5 | **承認消費＋`k1(prepared)` 保存直後に Cc 停止 → 復旧** | `a1` 消費済み、`k1.status=prepared`（未送信確定）、`run.status=running` | Cc 復旧ワーカー | `k1` は未送信確定なのでそのまま送信前再検査へ進むが… | `prepared → sent` の直前 | **【欠損④ R-04】** 現行 `launch-proposals/service.ts:343-386`＋`proposal-domain.ts:340-343` は `approved` で停止すると再起動後 `replay (launched:false)` を返し**永久停止**する。また設計案側も **`prepared` のまま停止中に `expiresAt` 切れ／権限失効／`taskRevision` 変更／`cancelIntent` 発生したとき、「消費済み `a1` を破棄して `waiting_person(d2)` に戻すのか `blocked` にするのか」が未定義** |
| 6 | `k1` を `prepared → sent` に更新して Conflux へ `Execute(approvalId=a1)` 送信 | `k1.status=sent` | Cc → Conflux | 提供者が `a1` を独立検証できない | 提供者受付 | **【欠損⑤ R-04】** `protocol:205` は「提供者は認可済みの検証経路で同一の許可を独立確認する。確認用 ID は権限を運ばない」と要求するが、**提供者が `a1` を検証するプロトコル操作が 6 操作にも AIFormat にも存在しない** |

---

### 経路 2：登録済みか分からないとき
**対象シナリオ**：登録先（Conflux）で確定 → 応答消失 → 人が取消 → 通知欠番 → 再接続 → 古い通知と成功が逆順に到着

| 手順 | 操作・順序（発生順 / 受信順） | 途中の保存内容 | 更新主体 | 拒否理由 / 競合処理 | 再開点 | 最終状態 / 契約で決まらない一手 |
|---|---|---|---|---|---|---|
| 1 | Cc が `k1(attempt=1)` を `prepared → sent` で保存し `Execute` 送信。Conflux は `e1(seq=1 accepted → seq=2 running → seq=3 succeeded, effect=committed, resultId=z1)` を確定・outbox 保存 | Cc: `k1.status=sent`, `execution=null`, `throughSeq=0`。<br>Cf: `e1(seq=3, succeeded, z1)` | Cc / Cf（各永続台帳） | — | 応答待ち | — |
| 2 | `Execute` 応答および `seq=1, 2` 通知が消失（接続断） | Cc: `k1.obs=unknown`, `execution=null` | Cc | `unknown` を失敗にも成功にもしない。再実行・代替登録禁止 | 再接続照合待ち | — |
| 3 | 人がワーク取消を指示 | Cc: `cancelIntent=requested`, `run.status=cancelling`, `cancelId=stop1` 保存、新規発行/再試行/代替を閉鎖 | Cc（権限・取消許可確認後） | 送信済みの可能性があるため `withdrawn-before-send` は不可 | `GetStatus(target=k1,attempt=1)` 待ち | **【欠損⑥ R-05】** `protocol:231` の `Cancel` は **`execution` と `expectedSeq` が必須**。この時点で Cc は両方不明なので `Cancel` を発行できず、`GetStatus` 依存になる。もし提供側が `seq=1 → seq=2` へ進行中なら `expectedSeq` 不一致で `STALE_CANCEL` となり、`protocol:264` の「新たな意思と許可を確認」により**通常のジョブ進行だけで人間への取消再承認ループ**が起きる |
| 4 | **受信順パターン A（再接続直後に `seq=3 terminal(succeeded)` 通知が欠番先着 → 後から `seq=2 running` 遅着）** | 1) `ev3(seq=3)` 受信：Cc は `k1, attempt=1` で `e1` を結合するが `seq=1,2` 欠番のため `receipt=buffered`, `throughSeq=0`。<br>2) `ev2(seq=2)` 遅着：… | Cf → Cc (`ReportEvent`) | `ev3` の内容検証OK、`ev2` は終端後なので状態巻戻し禁止 | `GetStatus` / `GetResult` による穴埋め照合 | **【欠損⑦ R-05】** `GetStatus` は最新 `seq=3` しか返せず欠番 `seq=1,2` を埋められない。**欠番が残ったまま `throughSeq` を `3` へ進めてよい条件**、および**終端確定後に遅着した `seq=2` への `receipt` が `stale` か `stored` か**が未規定（`throughSeq=0` のままだと提供者 outbox の停止・監査と矛盾） |
| 5 | **受信順パターン B（再接続後、先に `ev2(seq=2 running)` 到着 → Cc が `Cancel(e1, expectedSeq=2)` 送信 → 同時に `ev3(seq=3 succeeded)` 到着）** | Cf は `seq=3` 確定済みなので `Cancel` に `already-terminal`（または `STALE_CANCEL`）を返す。Cc は `GetResult(e1, z1)` で `succeeded, effect=committed` を確定 | Cc 照合＋Cf 応答 | `Cancel` の `STALE_CANCEL` / 応答消失で元処理を `failed` にしない。確定済み `succeeded` を `cancelled` で上書きしない | `register` 確定後の `cancelling` 精算 | — |
| 6 | `register` は `succeeded (effect=committed)` 確定、後続工程 `verify` (`build.record.read`) は未着手、かつ `cancelIntent=requested` | `k1`: `succeeded, effect=committed`。<br>`cancelIntent`: `requested`（`k1` には間に合わず） | Cc（単一 Tx） | 登録の確定事実と取消意図を分離保持 | run 終端判定 | **【欠損⑧ R-08】** `service-relay.md:339` 表示例は「ワークは `cancelled`、登録は成功、読み返しは未実施」とするが、1) `run=cancelled` は終端で再開不可なため**残存効果（`effect=committed`）の事後追跡・補償との接続**が未規定、2) `verify` を読取専用の事後確認として許すか（`service-relay:345`）`cancelling` の新規 `Execute` 禁止（`L315`）で止めるかが衝突 |

---

### 経路 3：本当に完了したか
**対象シナリオ**：審査合格 → `merged` と通知 → 出版保留 → 正規 push → Cc 停止 → 他コミットが main に追加 → 復旧（＋誤宛先・試行 merge・`bypassMerge`・空差分の偽陽性）

| 手順 | 操作・順序（発生順 / 受信順） | 途中の保存内容 | 更新主体 | 拒否理由 / 競合処理 | 再開点 | 最終状態 / 契約で決まらない一手 |
|---|---|---|---|---|---|---|
| 1 | 搬送受領証 (`transferReceipt`) → Revisor 審査合格 (`test_ok`) → マージ実行（ただし `deferPush` / GitHub 不達で**出版保留**） | **現行 Rv (`local-pr-service.mjs:1014-1028`)**：`status="merged"`, `checkStatus="test_ok"`, `publication="deferred"`, `publishedAt=null`, `mergeCommitSha=M1` | Revisor | — | 出版保留 (`pending`) | **【現行反例 R-06】** 現行 Cc は `revisor-local-pr-client.ts:88-107` が `publication`/`publishedAt`/`mergeCommitSha`/`bypassMerge` を**全て破棄**し、`runtime.ts:123-139`・`goal-machine.ts:107-124`・`revisor-merge-confirm.ts:49-56` が `status==="merged"` だけでタスク `done`・子セッション終了・`completion_detected` を発火する |
| 2 | `merged` 通知が Cc に到着 | 設計案：通知は `publication.state.read` 照会の契機のみ。`pushState=pending` のため未完了維持 | Cc | 出版保留による早期完了を拒否 | 出版完了待ち | — |
| 3 | Revisor が `revisor publish-pending` で正規 squash `M1` を `origin/refs/heads/main` へ push | **現行 Rv (`publish-pending.mjs:134-151`)**：`deletePendingPublishRef` 実行 → その後 `store.updatePullRequest(publication:"published", publishedAt)` | Revisor | — | 出版記録確定 | **【現行＋設計欠損⑨ R-06】** 現行 Rv は **push 成功後に `pending-publish` ref を先に消し、その後 `store.updatePullRequest` する**ため、間のクラッシュで store が `deferred` のまま永久復旧不能になる。さらに **`publicationId` / `receipt` / `pushedSha` / `target remote/ref` を Rv が永続化していない** |
| 4 | push 直後に Cc 停止。その間に他コミット `C2` が `origin/refs/heads/main` に追加され、remote tip は `C2`（`M1` は `C2` の祖先） | Cc 台帳は停止前（`pushState=pending`）のまま | — | — | Cc 復旧照合 | — |
| 5 | Cc 復旧（さらに遅延した古い失敗/保留通知が逆順到着） | 1) `publication.state.read` で `published, merge=M1, pushedAt, receipt` を取得。<br>2) `publication.main.verify` で remote `refs/heads/main` の tip=`C2` と `is-ancestor(M1, C2)=true (contains)` を確認。<br>3) 古い通知は旧試行/旧版として無視し二重 push しない | Cc（照合）＋Rv（読取） | `observedAt < pushedAt`、キャッシュ読取、別 repo/remote/ref は拒否 | 全証跡揃った時点で 1 回のみ `completed` | **【欠損⑩ R-06】** 1) `contains` の証明は `git ls-remote` だけでは不能であり、**fresh fetch＋`merge-base --is-ancestor` の実行責務とキャッシュ排除の検証方法（`proof` の構造）**が未定義。2) `target:id` の一致だけでは Rv 側 remote URL 改変を防げない（正規化 `repo + remoteUrl + refs/heads/main` 照合が必要） |
| 6 | **偽陽性反例 A：誤宛先 / GitHub 試行 merge SHA / notice-only CI** | 設計案：`wrong target`・Rv `local PR` 非対応・未出版により拒否 | Cc | `wrong target` / 証跡不足で未完了 | `blocked` | 契約上は拒否方針あり（ただし上記 remote URL 検証の厳密化要） |
| 7 | **偽陽性反例 B（新規発見）：`bypassMerge` によるマージ出版** | **現行 Rv (`local-pr-service.mjs:1014-1040`)**：`status="merged"`, `checkStatus="test_ok"`, `publication="published"`, `mergeCommitSha=M1`, `bypassMerge={...}` | Revisor → Cc | **契約に除外規定なし** | **誤って `completed` になり得る** | **【欠損⑪ R-06】** `protocol` §8.5.3 に `bypassMerge` の記録・拒否条件が欠落。緊急バイパスが通常完了・Revisor 合格件数に混入する |
| 8 | **偽陽性反例 C（新規発見）：空差分での `return baseSha`** | **現行 Rv (`local-merge.mjs:460-462`)**：rebase 後残余差分ゼロで新規 squash を作らず `mergeCommitSha = baseSha` を返却 | Revisor → Cc | **契約に `mergeCommitSha !== integrationBaseSha` 規定なし** | **push せずとも `contains=true` で誤完了し得る** | **【欠損⑫ R-06】** 既存の `baseSha` がそのまま `mergeCommitSha` になるため、未出版でも `origin/main` の祖先判定が通る |

---

## 2. 指摘一覧

| 指摘 ID | 重大度 | ANA 優先順・担当・関門 | 根拠の版とファイル行 | 最小の反例と影響 | 最小修正案 | 合格を示す試験・期待値 |
|---|---|---|---|---|---|---|
| **R-01** | **阻害** | P0 全・司令塔 / W02–W07 / W10・G0 | 設計：[Brief §2 L18, L23](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/ANA-Cc-Claude-Cloud-Implementation-Brief.md#L18-L23)<br>実装：[excubitor.catalog.yaml L39-45](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/excubitor.catalog.yaml#L39-L45), [ddd.md L19](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/spec/architecture/ddd.md#L19), `origin/feat/cpp-rewrite` (`49b432d9`) `native/CMakeLists.txt:10,25,28` & `spec/plan/2026-12-14-cpp-rewrite.md` (P7h) | `main` (`82e293a1`) を基準にブランチを切ると C++ ツリーが存在せず、Node/TS 新規実装も禁止のため着手不能。`feat/cpp-rewrite` (`49b432d9`) を使っても C++20・SQLite 直結・in-memory 台帳・`main` と 25 コミット乖離（`launch-proposals` 等未反映）・セッション起動系除外のため W02–W07 が成立しない | 本人判断（§6 選択肢 1）で Cc の実装ツリー・言語（C++20/23 か Node/TS か）・ベース SHA・ビルド入口を一意に凍結し、Brief §2 を整合修正（司令塔＋本人） | 決定された単一ベース SHA で W02–W07 のビルドコマンド・テスト入口が 1 系統に解決し、言語・ブランチ乖離ゼロ |
| **R-02** | **阻害** | P0①・W03 / 司令塔・G0 / G1 | 設計：[Brief W03 L90](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/ANA-Cc-Claude-Cloud-Implementation-Brief.md#L90), [同梱 service-relay.md L66, L211-220, 後半 L5, L78](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/service-relay.md#L211-L220), [上流 service-relay.md L291, L695](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/spec/design/service-relay.md#L291)<br>実装：[concordia-migrations.ts L15-23](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/db/postgres/concordia-migrations.ts#L15-L23), [schema.ts L3982-3991](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/db/schema.ts#L3982-L3991) | Horreum は上流草案で未実装と明記され非公開（HTTP 403）で契約不明。W03 が既存 SQLite/Postgres 直結で作れば D18/INV-19/#37 違反、Horreum 待ちなら P0 全体が停止。また現行 Postgres 移行は版 181 止まりで migration 188/190 欠落 | W03 の永続化ポート（抽象インターフェース＋単一 Tx 契約）を G0 で凍結し、P0-1 の実装先を「① Horreum 契約開示＋実装先行」「② Port 経由 Postgres/SQLite 暫定実装＋Ho アダプタ差替（本番受入は Ho 実証後）」のいずれかに本人決定（司令塔＋W03＋Horreum 所有者） | 単一 Tx で「イベント受領＋重複排除＋条件付き状態遷移＋送信予定保存」が全反映または全ロールバックし、旧担当世代の書込を拒否、KVS 消失後に復元できること |
| **R-03** | **阻害** | P0③・W01 / W05・G0 | 設計：[Brief W01 L78-82](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/ANA-Cc-Claude-Cloud-Implementation-Brief.md#L78-L82), [protocol §3.2 L100, §10.2](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/concordia-capability-protocol.ja.md#L100)<br>規約：[AIFormat service-transport.md L273-283](https://github.com/LUDIARS/AIFormat/blob/2aaddb03da7242c9af3e522b4684fc627c9b3878/protocol/service-transport.md#L273-L283) | 6 操作・業務エラーの `u16` 番号、ALPN、port、`length` 上限、`ping` 間隔、nlohmann_json での重複キー/禁止型検出方式、Cr 常時セッション失効照会 wire が未確定のまま W05/W06/QA へ渡すと、禁止されている仮番号送信か各担当の独自解釈が発生 | G0 を「G0a（論理型・状態遷移・CBOR 論理 fixture 凍結）」と「G0b（AIFormat 正式採番・ALPN/port/上限・Cr 失効 wire 確定）」に分離し、wire 実装と結合は G0b 通過を必須条件にする（W01＋AIFormat/Cr 所有者） | AIFormat 正本に 6 操作・エラー番号・ALPN・上限が確定登録され、重複キー CBOR・未採番番号・未認証 `params` を拒否する共通テストが通ること |
| **R-04** | **阻害** | P0②・W04 / W05・G0 / G1 | 設計：[protocol §5.2 L205, §7.2 L272](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/concordia-capability-protocol.ja.md#L205), [gap-assessment L73](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/ana-cc-gap-assessment.ja.md#L73)<br>実装：[launch-proposals/service.ts L250-386](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/launch-proposals/service.ts#L250-L386), [proposal-domain.ts L337-352](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/launch-proposals/proposal-domain.ts#L337-L352) | ①承認消費＋`prepared` 保存直後に停止→復旧時、期限切れ/権限失効/版変更が起きていた場合の処置が未定義（現行 `launch-proposals` は `approved` 停止で `replay` 永久宙吊り）。②提供者が `approvalId` を独立検証する通信手段が 6 操作に存在しない | ①`prepared → sent` 直前に `expiresAt`/権限/`taskRevision`/`inputHash`/`cancelIntent` を再検査し、失効時は未送信のまま `withdrawn-before-send` 記録＋`blocked`（または新 `decisionId` へ戻し、旧 `approvalId` 再利用不可）と明記。②提供者向け承認検証契約（Cr 署名付き承認トークンまたは独立照会操作）を W01 に追加（W01＋W04＋W05） | 承認消費直後にプロセス強制終了→①有効状態なら 1 回だけ効果実行、②停止中に権限失効/版変更したら未送信遮断＋`blocked`、③偽造/再利用 `approvalId` を提供側が拒否 |
| **R-05** | **阻害** | P0④・W06 / W01 / W05・G0 / G1 | 設計：[protocol §6.2 L231-232, §7.1 L264, §7.3 L278-283](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/concordia-capability-protocol.ja.md#L231-L232), [service-relay.md L326-330](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/service-relay.md#L326-L330) | ①応答消失時に `execution` 不明のまま取消指示を受けると `Cancel` 不能（必ず `GetStatus` 先行）。②`Cancel` に `expectedSeq` 必須かつ `STALE_CANCEL` で毎回「新たな人の許可」を要求するため、通常進捗（`seq=1→2`）だけで取消が毎回人待ちに戻る。③`seq=3 terminal` 先着で `buffered`(`throughSeq=0`) 後、`GetStatus` は `seq=1,2` を返せず `throughSeq` 前進条件と遅着 `seq=2` の `receipt` が未定義 | ①`Cancel` は `(target, execution?, cancelId, validUntil, reason)` とし、`expectedSeq` は「任意または最新 `seq` 取得後の再試行を同一 `cancelIntent` 権限内で許可（有効期限・対象不変の範囲内）」に改訂。②`GetResult` で確定終端を検証できた場合は欠番 `seq < terminal.seq` を `superseded-by-terminal` として `throughSeq=terminal.seq` へ前進させ、遅着旧 `seq` の `receipt` は `stale` 固定と明記（W01＋W06） | 応答消失→人取消→`seq=3 succeeded` 欠番先着→`seq=2 running` 遅着の順で注入し、再実行ゼロ・`register=succeeded` 保持・`throughSeq=3` 確定・`seq=2` は `stale` 応答で巻戻しなし |
| **R-06** | **阻害** | P0⑤・W07 / W02・G1 | 設計：[protocol §8.5.2-8.5.3 L245-275](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/concordia-capability-protocol.ja.md#L245-L275)<br>実装：[Revisor local-pr-service.mjs L1013-1040](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/src/local-pr-service.mjs#L1013-L1040), [local-merge.mjs L460-462](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/src/local-merge.mjs#L460-L462), [publish-pending.mjs L134-151](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/src/publish-pending.mjs#L134-L151), [Cc revisor-local-pr-client.ts L88-107](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/pr/revisor-local-pr-client.ts#L88-L107), [revisor-merge-confirm.ts L49-56](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/pr/revisor-merge-confirm.ts#L49-L56), [goal-machine.ts L107-124](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/goal-machine.ts#L107-L124), [runtime.ts L123-139](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/runtime.ts#L123-L139) | ①現行 Rv は `publish-pending` で `deletePendingPublishRef` を `store.updatePullRequest` より先に実行するため、クラッシュすると push 済みなのに `deferred` 固定になり、`publicationId`/`receipt`/`pushedSha` も未保存。②現行 Cc は `status==="merged"` で早期完了。③設計案に **`bypassMerge` 除外** と **空差分 `mergeCommitSha === baseSha` 偽陽性防止**、**`contains` 証明時の fresh fetch＋`observedAt >= pushedAt`＋正規化 remote URL 照合** が欠落 | ①Rv 側で `publicationId`/`pushedSha`/`remoteUrl`/`remoteRef`/`bypassMerge` を永続化し、`store.updatePullRequest` 後に `pending-publish` ref を削除（または起動時再照合）。②完了条件に `bypassMerge == null`・`mergeCommitSha !== integrationBaseSha`（空差分は専用状態へ）・fresh fetch による `merge-base --is-ancestor`・`observedAt >= pushedAt`・正規化 remote 一致を追加（W07＋W01） | `deferred`・`bypassMerge`・空差分 `baseSha` 返却・別 remote/ref・試行 merge・`push` より古い観測の全てで未完了となり、正規 squash＋後続コミット追加後のみ `contains` で 1 回 `completed` |
| **R-07** | **重大** | P0②・W04 / W02 / W03・G1 | 設計：[gap-assessment L65, L71-74](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/ana-cc-gap-assessment.ja.md#L71-L74), [priorities L10](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/ANA-Cc-priorities.ja.md#L10)<br>実装：[card-discard-policy.ts L17-54](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control-cards/card-discard-policy.ts#L17-L54), [answer-question.ts L146-175](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control/answer-question.ts#L146-L175) | ①`decisionId`（保留時）と `approvalId`・`kick`（承認消費時）の生成順序と 1:1/1:N 関係が未固定。②Web と Discord 同時回答で「同一人・同選択」vs「異選択・別人」の応答規則が未統一。③現行 `card-discard-policy` は新ワーク出所を未登録、`answer-question.ts` は DB 更新とイベント発火が非原子 | W01/W04 で `decisionId → approvalId → kick` の生成順（保留時に `decisionId`＋`decisionRev` 確定、回答消費 Tx 内で `approvalId` と `kick(prepared)` を同時採番）を固定し、同時回答は「`requestId` 一致かつ同一人・同一選択は冪等返却、それ以外は `409 decision_already_consumed`＋監査記録」と規定。ワーク判断を `SESSIONLESS_JUDGMENT_SOURCES` 相当の独立出所に登録（W04＋W01） | 元セッション終了＋Cc 再起動後にカード残存、Web と Discord 同時回答（同選択/異選択の両方）で 1 件のみ消費・1 件のみ `kick(prepared)` 生成、DB/イベント欠落ゼロ |
| **R-08** | **重大** | P0④・W06 / W02・G1 | 設計：[service-relay.md L315, L334, L339, L345](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/service-relay.md#L334-L345) | `register` が `succeeded(effect=committed)` 確定後、`verify` 前に取消されると表示例は `run=cancelled` とするが、①終端 `cancelled` は再開不可のため残存効果の追跡/補償経路が切れる、②`cancelling` 中の新規 `Execute` 禁止（L315）と「照合継続」（L345）が `verify`（読取 `Execute`）で衝突 | `run` 終端レコードに `residualEffects[]`（`committed/partial/unknown` の工程一覧と補償要否）を必須化。`cancelling` 中に許すのは既存 `kick` の `GetStatus`/`GetResult`/`Cancel` のみで新規 `Execute`（`verify` 含む）は発行せず、`effect=committed` 残存時は `cancelled` に `residualEffects` を付帯して明示表示（補償は別ワーク/後継 run）と整理（W06＋W02） | `register` 確定＋取消競合時に `register=succeeded(committed)`・`verify=not_started`・`run=cancelled`・`residualEffects=[k1]` が整合記録され、`verify` の新規 `Execute` が発行されない |
| **R-09** | **重大** | P0①③④⑤・司令塔 / W02–W07 / W10・G0 / G1 | 設計：[Brief §3 L46-49, §5](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/ANA-Cc-Claude-Cloud-Implementation-Brief.md#L46-L49)<br>実装：[src/bootstrap/core.ts](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/bootstrap/core.ts)（4,452 行）, [src/db/schema.ts](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/db/schema.ts)（4,041 行）, [src/control-cards/sources.ts](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control-cards/sources.ts), [src/control-cards/card-domain.ts](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control-cards/card-domain.ts) | 7 担当（W02–W07, W10）が Concordia の起動結線・DB 移行連番・ルート登録・カード出所へ同時に変更要求を出す構造で、統合時に大規模マージ衝突と移行番号衝突が必然。また P1（Actio/Nexus/Lictor/Genius）抜きで G1 を通す代替入力仕様が Brief に欠落 | G0 で `OWNERS.md` に共有ホットスポットの単一編集者を明記し、各担当は独立ディレクトリ＋登録用プラグイン関数のみ実装、結線と DB 移行番号採番は司令塔（または W03）に一元化。併せて G1 用代替入力契約（§3 G1 表参照）を凍結（司令塔） | 各担当ブランチ間の差分ファイル重複ゼロ、かつ P1 実サービス未接続の隔離環境で G1 全縦断ケースを合成入力で再現可能 |
| **R-10** | **重大** | P1⑥・W08 / W09 / W10 / W03・G0 / G2 | 設計：[Brief W08–W10 L115-128](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/ANA-Cc-Claude-Cloud-Implementation-Brief.md#L115-L128), [priorities L21](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/ANA-Cc-priorities.ja.md#L21), [gap-assessment §6 L126-136](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/ana-cc-gap-assessment.ja.md#L126-L136)<br>実装：[guard.ts L81-109](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control/goal-stop-question/guard.ts#L81-L109), [core.ts L3854-3874](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/bootstrap/core.ts#L3854-L3874) | ①`LUDIARS/Nexus` 非公開のため W08 の双方向契約が未確定。②P0 で記録を始めなければ後から復元不能な ANA 計測項目（カード表示可能時刻、操作権種別、起動構成/非起動対象、編集〜確認〜合流の各タイムスタンプ、計測定義版）が W01/W03 の永続スキーマ要件に明示されていない。③既存 `workflow-inject-defaults.ts:19` が「進捗の正本は Actio の task status」と宣言しており W09/不変条件 1 と真っ向から矛盾 | ①W01/W03 の P0 イベントスキーマに §3 G2 の必須計測フィールドを最初から組み込む。②W09 で `workflow-inject-defaults.ts:19` の正本文言更新と、Genius 棄権時・個人契約抑止時のカード自動遷移を明文化。③W08 は Nexus 契約開示までスタブ止まりに限定（W01＋W03＋W08–W10） | 同一イベント集合を逆順・重複付きで再集計し全指標が一致、かつ個人契約抑止・Genius 棄権/障害で必ず `waiting_person` に留まり無断回答ゼロ |
| **R-11** | **改善** | G3・司令塔 / QA・G3 | 設計：[Brief §7 L154-178](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/ANA-Cc-Claude-Cloud-Implementation-Brief.md#L154-L178) | ①実装作業管理用の `STATUS.md` と製品 Cc のワーク台帳が用語（`running`/`waiting_human`/`verified`/`published`）を共有しており混同リスクがある。②L155 の英語状態 7 値と L170 報告テンプレートの日本語 6 値（`not_started` 欠落）が不一致。③提出・個別合格・統合・正式出版・実環境確認の 5 段階の記録列が `STATUS.md` で分離されていない | `STATUS.md` を「実装プロジェクト管理専用の作業ディレクトリ外（または `docs/plans/` 等の隔離管理文書）で司令塔のみ更新、製品 DB とは完全非連動」と明記し、5 段階（提出/個別合格/G1-G2 統合/正規出版/実環境確認）を別列化、日英状態 enum を 1 対 1 で統一（司令塔） | `STATUS.md` 更新が製品 Cc ワーク台帳に一切影響せず、かつ「個別合格」「統合」「出版」「実環境」が別列で監査可能 |
| **R-12** | **改善** | P0③・W01 / W05・G1 | 設計：[protocol §9 L286, L327-340](https://github.com/LUDIARS/Concordia/blob/c1f3debb22aad75ace44f0402423d3af8945c25e/spec/design/ana-cc-neon-review/concordia-capability-protocol.ja.md#L286) | §9 L286 は「下位の応答本文だけに依存する孫呼出し構成は不合格（Cc 仲介か送信観測の起点反映が必須）」とするのに、直後の L327–340 で `conflux → cernere (checkSubject)` という Cc 非経由の直接呼出しを正常例として記載しており、Cf が Cr 呼出直後に落ちると `r1` の `req` が消失して自己矛盾する | Cr 失効照会などの認証基盤直接呼出しを「例外として応答到達分のみ併合（未到達時は親の `res:{observed:false}` で表現）」と明記するか、送信観測の外部集約要件を認証基盤呼出しから分離して矛盾を解消（W01＋W05） | 親 `conflux` が `cernere` 呼出し直後に切断したテストで、仕様通りの `trace`（親 `observed:false`）が契約違反にならずに返却される |

---

## 3. 並列計画の審査（G0–G3 判定と解除条件）

### G0（契約固定）：**不足（阻害あり）**

- **凍結すべき対象と変更時の再検証担当**
  - **凍結物**：①共通 ID 体系（`workId / runId / stepInstanceId / stateRevision / kick / attempt / execution / decisionId / approvalId / cancelId / transferReceiptId / publicationId`）、②状態 enum 4 層（提供者実行・Cc kick 観測・Cc run・業務対象）と許容遷移表、③カタログスキーマと `declRev` 決定的 CBOR 規則、④6 操作＋承認検証契約のメッセージ型・エラー優先順、⑤ANA 必須計測イベントスキーマ、⑥共通正常/異常系 fixture、⑦ベースリポジトリ SHA・ビルド入口・`OWNERS.md`。
  - **変更時再検証**：型・状態遷移・エラー変更 → W02–W07・QA 全員再検証；カタログ/通信版変更 → W01・W05・W06・W07・QA；承認/カード型変更 → W02・W03・W04・W09・W10・QA；完了証跡型変更 → W02・W03・W07・W10・QA。
- **W02–W07 の識別子・状態統一性**：現状は `decisionId` vs `approvalId` vs `kick` の生成順（R-07）、`Cancel` の `execution`/`expectedSeq`（R-05）、`residualEffects`（R-08）、`bypassMerge`/空差分（R-06）に隙間があり、このまま配ると各担当が独自フィールドを追加する危険が高い。
- **C++23 方針と現物の照合（重大乖離）**：
  - `excubitor.catalog.yaml:39-45` は `runtime: node`, `command: node dist/server.js`（他 5 サービスも全て Node）。`Actio` / `Excubitor` / `Revisor` の各 `excubitor.catalog.yaml` も `runtime: node`（`Lictor` のみ `runtime: app` CLI で `cpp/` あり、`Excubitor` は `native/` 移行中）。
  - `Concordia` `main` (`82e293a1`) に C++ ファイルは 0 本。`origin/feat/cpp-rewrite` (`49b432d9`) にある `native/` は **C++20**（C++23 ではない）、`lapilli::sqlite` 直結、台帳は in-memory、P7h 途上でセッション起動・`goal-machine`・`launch-proposals` が未移植・対象外。
- **G0 解除条件**：R-01（実装ツリー/言語/ベース SHA 確定）、R-02（永続化ポートと Horreum 境界確定）、R-03（AIFormat 正式採番または G0a/G0b 分離合意）、R-04・R-05・R-06・R-07・R-08 の契約追記、`OWNERS.md` 確定。

---

### G1（P0 結合）：**不足（一部確認不能）**

- **W02–W07 の競合箇所**
  - **W02 × W03 × W04**：`decision` 消費と `run` 遷移（`waiting_person → running`）と `kick(prepared)` 生成を**同一トランザクション**で実行しないとクラッシュ時に不整合になる（R-04）。
  - **W02 × W05 × W06**：`ReportEvent` の重複排除・`buffered` 保存・`GetStatus`/`GetResult` 照合・`Cancel` 発行が同一 `run` の `stateRevision` を奪い合う。`prepared → sent` 更新時にも `cancelIntent` を同一ロック/CAS で検査する必要がある。
  - **W02 × W07**：現行 `src/taskflow/runtime.ts:123-139` と `goal-machine.ts:107-124` が `localPr.status === "merged"` で独自にタスク `done`・子セッション終了・`completion_detected` を発火する旧経路と、W07 の正規出版＋remote 実測ゲートが競合する（旧経路から新 `work.completed` への抜け道遮断が必須）。
- **W03 保存候補 vs D18**：`LUDIARS/Horreum` が確認不能のため「確認不能＋不足」（R-02）。
- **P1 実装なしで P0 を試験するための代替入力（G1 ハーネス仕様）**
  - **Actio 代替（W09 なし）**：固定 JSON/CBOR の静的 `TaskBasis`（`taskId, revision, goalRef, preconditions[], criteria[]`）と、途中で `revision` を進めるテスト用スタブ（改訂差分による `blocked` 検証用）。
  - **Nexus / Lictor 代替（W08 なし）**：セッション終了・再接続・異常終了を擬似発火する決定論的インプロセス/ローカル Mock Worker（`session.ended` 発火後にカードが残存することを確認）。
  - **外部提供者代替（W05/W06 用）**：共通 6 操作を話す合成プロバイダ 3 種（①同期読取＋非同期書込の擬似 Conflux、②応答消失・欠番・逆順・`STALE_CANCEL`・遅着を注入する故障注入プロバイダ、③Cc 変更ゼロでの動的追加を実証する第 3 の合成プロバイダ）。
  - **Revisor＋Remote 代替（W07 用）**：隔離ローカル bare git リポジトリを `origin` とするテスト用 Git 環境＋出版保留・`publish-pending`・後続コミット追加・`bypassMerge`・空差分・誤 remote を再現する合成/隔離 Revisor インスタンス。
  - **Genius 代替（W09 なし）**：P0 では未接続（`waiting_person` が Genius なしで完走すること、および参考意見スタブが承認を作らないことのみ確認）。
  - **Cernere 代替**：テスト用ローカル鍵ペア＋失効フラグ切替可能な Mock Verifier（本番・実ユーザー資格不使用）。

- **G1 解除条件**：G0 全解除＋上記代替入力を用いた隔離環境での W02–W07 統合試験（Brief §6 ケース 1–6＋三つの反証経路の全パターン）の QA 独立再現 PASS。

---

### G2（P1 結合）：**確認不能（Nexus 非公開）＋不足**

- **W08（Nexus/Lictor）**：`LUDIARS/Nexus` が HTTP 403 で閲覧不能のため、Cc 側 `src/federation/protocol.ts` との対向契約・貸出失効と業務取消の境界・起動入口の一本化が **確認不能**。
- **W09（Actio/Genius）**：
  - 現行 `src/control/workflow-inject-defaults.ts:19` が「進捗の正本は Actio の task status」としており、不変条件 1 と矛盾（要更新）。
  - Genius は `guard.ts:81-109` に棄権条件・根拠記録、`core.ts:3854-3874` に個人契約の無人入力抑止があるが、**「Genius 参照結果（根拠版・候補・採否）と、後日の人間確認 outcome を別記録し、破棄カードを除外し、本人承認が必要な工程では proceed でも必ず `waiting_person` へ渡す」** 結合契約が W04 の `decisionId` スキーマに未接続。
- **W10（Cc UI・ANA 計測）**：
  - 操作権に応じた表示（閲覧のみの主体に決裁ボタン・機密本文・他 tenant/非開示トレースを出さない、`control-cards.md` CC-V5-INV-06 の loopback/Web SSO 制約維持）の認可マトリクスが未固定。
  - **ANA 比較条件**：最小構成（Pictor/Ergo 等）と全構成で「同一作業・同一製品版・同一計測環境・同一完了条件・欠測/未完の非除外」を担保するため、比較バッチ ID と環境仕様の記録が必要。
- **P0 から記録を始めなければ後から復元できない必須指標（W01/W03 スキーマに最初から入れるべき項目）**
  1. `work_started_at`（Cc 単調時刻/UTC）および `taskBasis.revision`・`criteria[]`・`definitionRev`・`catalogPins[]`・`metricsSchemaVersion`
  2. `decision_visible_at`（判断カードが表示可能になった時刻）、`decision_answered_at`（有効回答受理時刻）、`work_resumed_at`（実行再開時刻）、`actor_kind`（`human` / `genius` / `system`）—— 回答待ち時間と再開遅延、人間介入回数（再送・Genius・起動券除外）の算出に必須
  3. 障害/復旧タイムスタンプ：`disconnect_detected_at`、`reconcile_completed_at`、`cancel_requested_at`、`cancel_confirmed_at`、重複イベント件数、実二重効果フラグ、旧許可拒否件数
  4. ANA 構成・工程時刻：`startup_profile`（最小/全構成）、`launched_components[]`、`skipped_components[]`、`initial_boot_ms`、`first_edit_at`、`first_verify_at`、`product_merged_at`、`cpu_peak` / `mem_peak`、`token_cost`（未取得時は `null`＋`not_measured`、推定値禁止）
  5. ワーク分類：`work_category`（通常実装 / 例外 `anatomia-feat-cpp-native` 等）—— 例外を Revisor 合格分母から確実に分離するため
- **G2 解除条件**：`LUDIARS/Nexus` 契約開示と対向試験計画確定、上記計測フィールドの P0 台帳組み込み完了、W08–W10 結合＋QA 独立再現 PASS。

---

### G3（完了）：**不足（運用分離の明確化要）**

- **QA 独立再現性**：Brief §6 の「別クローン・固定 SHA・コマンド・ログ・終了コード保存」は設計上成立。ただし「実装担当の提出」「担当別個別合格」「G1/G2 統合」「Revisor 審査＋正規出版＋remote 実測」「本社/Windows 実環境確認」の 5 段階を `STATUS.md` と最終報告で混同しないよう、別列と必須証跡リンクを強制する必要がある（R-11）。
- **`STATUS.md` と製品 Cc ワーク台帳の競合検証**：両者は**用途・正本・更新者を完全分離**すべき。
  - `STATUS.md`：今回の並列開発プロジェクトの進捗管理表。更新者は**司令塔のみ**。製品 DB や Cc API から読まない。
  - 製品 Cc ワーク台帳：Cc 自身が永続化する本番/試験データの `work/run/step/attempt`。更新者は **Cc ランタイムのみ**。
  - 現状は状態名（`running`/`waiting_human`/`verified`/`published`）が重複し、Brief §7 L155 と L170 の語彙も不整合なため修正が必要（R-11）。
- **G3 解除条件**：G1・G2 通過、未解決の阻害/重大指摘ゼロ、`STATUS.md` の 5 段階分離、隔離環境での全縦断 E2E PASS、正規 Revisor 経路での出版・remote `main` 実測完了（実サービス稼働・Windows 実機確認が未実施なら「未確認」と明記し切替不可を維持）。

---

## 4. 所有ファイルの競合一覧と単一責任者割当

### Node/TS ツリー（`main` `82e293a1` ベースの場合）

| 共有ホットスポット | 触りたがる担当 | 競合リスク | 推奨単一所有者と回避策 |
|---|---|---|---|
| `src/bootstrap/core.ts`（4,452 行） | W02, W03, W04, W05, W06, W07, W08, W09, W10 | 全担当の DI・イベント購読・HTTP ルート登録が集中し確実に衝突 | **司令塔が単独所有**。各担当は `src/<domain>/bootstrap-register.ts` を提供するのみ |
| `src/db/schema.ts`（4,041 行）& `src/db/postgres/concordia-migrations.ts` | W02, W03, W04, W05, W06, W07, W10 | 移行連番（現在 190）と Postgres baseline（版 181 止まり）の衝突 | **W03 が単独所有**。他担当は DDL 要求書を提出し W03 が連番・SQLite/PG/Ho 整合を一括適用 |
| `src/control-cards/card-domain.ts` & `sources.ts` & `card-discard-policy.ts` | W04, W02, W09, W10 | `CardSourceKind` 追加と破棄対象外リストの衝突 | **W04 が単独所有**（W02/W09 は出所アダプタのインターフェース経由） |
| `src/taskflow/runtime.ts` & `goal-machine.ts` | W02, W07, W09 | 旧 `merged` 早期完了経路と新ワーク遷移の衝突 | **W02 が `runtime.ts`、W07 が `pr/revisor-*` と完了証跡ゲートを所有**し、接点は W01 契約の単一ポートに固定 |
| `src/api/*` ルート登録・`web/src/pages/Control.tsx` | W04, W05, W07, W10 | ルート追加・UI パネル配置の衝突 | API 登録は**司令塔**、Web UI は **W10 が単独所有** |

### C++ ツリー（`origin/feat/cpp-rewrite` `49b432d9` ベースの場合）

| 共有ホットスポット | 触りたがる担当 | 競合リスク | 推奨単一所有者と回避策 |
|---|---|---|---|
| `native/CMakeLists.txt`（ソース列挙・ターゲット定義） | W02–W07, W10, QA | 新規 `.cpp` / テスト追加で全担当が同一行を編集 | **司令塔が単独所有**（またはドメイン別 `CMakeLists.txt` へ事前分割） |
| `native/src/main.cpp`・`native/src/app/*`・`native/src/http/*` | W02–W07, W10 | 起動結線・HTTP ルータ登録の集中 | **司令塔が単独所有** |
| `native/src/control_cards/*`・`native/src/pr/revisor*` | W04, W07 | 既存 C++ 移植済み（P7h）ファイルへの変更集中 | W04 が `control_cards/`、W07 が `pr/revisor*` を単独所有 |
| 共通型ヘッダ（`native/src/shared/*` 相当） | W01–W07 | 型変更が全ビルドに波及 | **W01＋司令塔が単独所有**し G0 凍結 |

---

## 5. 確認不能な契約と必要な証拠

本レビューで外部アクセス権・環境制約により確認できなかった事項（これらが揃うまで該当領域は未確認のまま扱う必要があります）：

1. **`LUDIARS/Horreum`（HTTP 403・非公開）**
   - 確認不能：登録済み名前付き文の版管理、複数更新の単一 PostgreSQL トランザクション（「書込の束」）の保証、条件付き更新（CAS）と世代フェンスの表現、KVS の揮発仕様、クライアントプロトコルと対応言語（C++ / Node）。
   - 必要証拠：Horreum 契約仕様書（固定 SHA）、単一 Tx のコミット/ロールバック/競合テスト、Cc からの対向試験ログ。
2. **`LUDIARS/Nexus`（HTTP 403・非公開）**
   - 確認不能：Cc `src/federation/protocol.ts` との双方向プロトコル版、貸出（lease）の更新/失効/取消と業務取消の対応、未 ACK 復旧、`excubitor.catalog.yaml` の実コード。
   - 必要証拠：Nexus 側プロトコル仕様と実装（固定 SHA）、両端対向試験の再現コマンドとログ。
3. **Revisor 運用環境と既存 CI 失敗**
   - 確認不能：`reviewScratchRoot` の実効パスと空き容量実測、Cloud 成果物搬送経路（`src/cloud-work/git-return.ts`）の本社配備・稼働状況、Concordia (`82e293a1`)・Revisor (`5def65e3`)・Actio (`c9634bea`) の各固定版 CI 失敗の根本原因。
   - 必要証拠：対象ホストでの `reviewScratchRoot` 観測ログ、各リポジトリ CI 失敗の切り分け記録、隔離テストリポジトリでの搬送〜出版〜remote 実測ログ。
4. **Cernere 失効照会・承認検証と Windows 実機環境**
   - 確認不能：Cr 常時セッションの wire 仕様、計画停止時の失効扱い、提供者側での `approvalId` 独立検証手段、Windows 常駐版の各サービス構成。
   - 必要証拠：AIFormat / Cernere の合意済み仕様（固定 SHA）、Windows 実行環境での実試験ログ（Linux 結果で代用不可）。

---

## 6. 本人判断が必要な選択肢

G0 を解除して並列着手へ進む前に、以下の 5 点について本人決定が必要です。

1. **Cc の実装ツリーと言語正本（R-01）**
   - **案 A（推奨・最短で P0 到達）**：今回の ANA–Cc P0 は `main` (`82e293a1`) の Node/TS 正本（または明確なドメイン境界）で通し、C++ 移行（`feat/cpp-rewrite`）とは別工程に分離する（Brief §2 の C++23 制約を改訂）。
   - **案 B**：`origin/feat/cpp-rewrite`（現在 C++20）を `main` と同期・再設計したうえで、C++20/23 に全面一本化する（ただし in-memory 台帳の永続化、未移植 25 コミット分の統合、C++20→23 統一、セッション系除外方針の撤回が先行必須となり工期大幅増）。
   - **案 C**：ワークフロー運営エンジンだけを独立した C++23 サービス/バイナリとして新設し、既存 Node/TS の Cc と明確な境界で接続する（ただし「切替・旧版フォールバックを増やさない」「Cc 本体プロセスで動かす (D5)」との整合再定義が必要）。

2. **W03 永続化と D18（Horreum）の進め方（R-02）**
   - **案 A（推奨）**：W03 に Horreum 非依存の永続化ポート（単一 Tx・CAS・世代フェンス契約）を定義し、P0 開発・隔離試験は PostgreSQL（または既存ストア）アダプタで先行し、Horreum 実装完了後に Ho アダプタへ差し替えて本番受入（#37）を通す。
   - **案 B**：Horreum の仕様開示・実装完了まで W03 以降の全 P0 実装を凍結して待つ。

3. **AIFormat 6 操作・エラー・ALPN の採番と G0 分割（R-03）**
   - **案 A（推奨）**：G0 を「G0a（論理契約・CBOR 論理 fixture 凍結）」と「G0b（AIFormat 正式採番・ALPN/port/上限・Cr 失効 wire 確定）」に分け、G0a 後に W02–W04/W07 の内部ドメインと合成テストだけ先行、wire 実装（W05/W06 通信層）は G0b まで待機。
   - **案 B**：AIFormat で先に正式採番と `service-transport.md` の未確定項目をすべて確定させてから G0 を一括通過する。

4. **提供者側での `approvalId` 独立検証方式（R-04）**
   - **案 A（推奨）**：Cernere が承認の拘束項目（`approvalId, role, taskRevision, kick, pin, inputHash, expiresAt`）に署名した単回承認証明（PASETO）を発行し、提供者が Cernere 公開鍵＋Cr 失効照会でオフライン/独立検証する（Cc への逆照会不要）。
   - **案 B**：AIFormat 共通契約に 7 つ目の操作（`VerifyApproval`）を追加し、提供者が Cc（または承認台帳）へ独立照会する。

5. **登録確定 (`effect=committed`) 後に後続 `verify` 前に取消された run の終端扱い（R-08）**
   - **案 A（推奨）**：`run.status = cancelled` とし、`residualEffects: [k1(committed)]` を必須記録、補償が必要なら人の明示判断で別ワーク/後継 run を起こす（`verify` は発行しない）。
   - **案 B**：`effect=committed` の残存効果がある場合は自動的に `cancelled` で閉じず `blocked` に止め、人が「残存を容認して `cancelled` 確定」または「補償ワーク起票」を選んでから終端にする。

---

## 7. 確認した反例と未検証部分の記録

- **本レビューで静的コード・仕様照合により確認した主な反例**
  - `main` (`82e293a1`) の C++ 不在と `feat/cpp-rewrite` (`49b432d9`) の C++20・SQLite 直結・in-memory 台帳・`main` +25 コミット乖離。
  - `src/launch-proposals/service.ts:251-386` ＋ `proposal-domain.ts:340-343` の `approved` クラッシュ後 `replay` 永久停止。
  - `src/control-cards/card-discard-policy.ts:17-54` のセッション終了時即破棄と、`src/control/answer-question.ts:146-175` の DB 更新・イベント発火の非原子性。
  - `src/db/postgres/concordia-migrations.ts:15-23` の Postgres 移行停止（版 181 相当、`188`/`190` 未反映）。
  - `Revisor/src/local-pr-service.mjs:1013-1040`（`deferred` でも `status:"merged"`、`bypassMerge` でも `status:"merged", checkStatus:"test_ok", publication:"published"`）、`local-merge.mjs:460-462`（空差分での `return baseSha`）、`publish-pending.mjs:134-151`（`deletePendingPublishRef` 先行と `publicationId`/受領証不在）。
  - `Concordia/src/pr/revisor-local-pr-client.ts:88-107` の出版項目ドロップ、`revisor-merge-confirm.ts:49-56`・`goal-machine.ts:107-124`・`runtime.ts:123-139` の `merged` 単独早期完了、`sync-pr-evidence.ts:35-39` の `reflection:"unknown"` 固定、`workflow-inject-defaults.ts:19` の Actio 正本文言との矛盾。
  - `Cancel(execution, expectedSeq)` の応答消失時デッドロック / `STALE_CANCEL` 再承認ループ / 欠番先着 `buffered` の `throughSeq` 停滞 / §9 孫呼出しトレースの自己矛盾。
- **未検証部分**
  - すべての単体/結合テストの実行、実サービス稼働、ネットワーク/TLS 1.3 mTLS/CBOR の実パケット検証、Windows 実機環境、`LUDIARS/Horreum` および `LUDIARS/Nexus` の仕様・コード、ANA 計測の実測値・効果数値は本レビューでは一切未実行・未確認です。
