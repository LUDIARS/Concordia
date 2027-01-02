---
id: CC-SESSION-RUNS
title: クラウドのセッションで 1 回だけ動かす台帳 (C++ 版)
type: feature
service: concordia
domain: session-runs
status: draft
---

# クラウドのセッションで 1 回だけ動かす台帳 (C++ 版)

> 所属ドメイン: [`session-runs`](../domains/session-runs.domain.json)

登録したワークフローの仕事を、短命のクラウドのセッションで動かすための台帳。
**Cc が要求を受け、登録の範囲を確かめ、1 回限りの鍵を発行し、1 つのセッションにだけ実行を許す。**
価値は UX-CC-W2 (重複せずに再開できる) と UX-CC-W5 (中断しても安全に続けられる)。

ここにあるのは台帳と、起動役・ランナーが呼ぶ口まで。起動口を実際に呼ぶ起動役 (Nexus の `nexus-launcher`) とランナー (Excubitor の `excubitor-session-runner`) は、それぞれのリポジトリにある。
ここの試験は、どちらも偽物で行う (本物の実行ファイルをつないだ通しの試験は、取り次ぎの文書の第 5 章)。別の PC で動かすときの取り次ぎは [session-run-relay](session-run-relay.md)。

## 1. 利用者の決定 (2026-12-29、原文)

| 決めたこと | 原文 |
|---|---|
| 依頼ごとの承認は挟まない。鍵があれば自動で起動し、無ければ起動しない | 「承認はワークフローの依頼を止めずCcから渡されたキーがあれば自動実行ね」 |
| 登録したワークフローは個人契約で動かしてよい。名前で登録した本人の仕事だけ | 「個人契約でよい」 |
| 登録したワークフローの撮影は、軽くてもクラウドに出せる。1 日の回数に上限を付ける | 「軽い撮影も出す」 |
| 1 回の実行だけに効く鍵を作る。撮影と常駐サービスの合否を分ける。LLM の要らない撮影を例外にする | 「4つともおすすめで」 |

どのワークフローに鍵を出すかの**登録と、範囲・上限の変更は、人が決める**。1 日の回数の上限の数はまだ決まっていないので、既定値を持たず、登録のときに必ず書く欄にする。

## 2. 役割

| | 持つ物 | 持たない物 |
|---|---|---|
| Cc (この台帳) | 要求・鍵・実行権・世代・登録。正本はここだけ | 起動口の呼び出し、製品のプロセス |
| 起動役 (Nexus) | 鍵を Cc に確かめ、起動口を 1 回呼び、受付の番号を返す | 仕事の選別・承認・送り直し |
| ランナー (Excubitor の部品) | 1 件を受けて動かし、片付けて返す | 永続する台帳・自動の再起動・登録の編集 |

連合のタスク台帳 (`federation_tasks`) は、作業者への依頼文を配るための物なので相乗りしない。

## 3. 不変条件

| ID | 守ること |
|---|---|
| CC-RUN-INV-01 | 鍵が無い、または鍵を確かめられない要求は、起動も実行も許さない |
| CC-RUN-INV-02 | 1 つの試行 (`attemptId`) の起動は 1 回だけ許す。応答を失っても、もう一度は許さない |
| CC-RUN-INV-03 | 1 つの試行の実行権は 1 つのランナーだけが持つ。同じランナーの送り直しには同じ許可を返す |
| CC-RUN-INV-04 | 期限が切れて見えなくなった物は `unknown` にし、待ちへ戻さない。成功にも失敗にも寄せない |
| CC-RUN-INV-05 | 渡し直していないので、同じ持ち主の遅れた結果は受け取る。持ち主でない者の結果では状態を変えない |
| CC-RUN-INV-06 | DB を前の控えに戻したら世代を上げ、終わっていない要求を全部 `unknown` にし、人が再開するまで何も起動しない |
| CC-RUN-INV-07 | 古い世代の起動・`claim`・重複防止キーを断る |
| CC-RUN-INV-08 | 同じ重複防止キーで中身が違えば断る。キー・ハッシュ・結論は消さない |
| CC-RUN-INV-09 | 登録の範囲に入らない依頼を、近い項目に読み替えない |
| CC-RUN-INV-10 | 鍵の値を DB・ログ・一覧・起動役への応答に出さない。DB にはハッシュだけを残す |
| CC-RUN-INV-11 | 支払い・公開・マージ・本番の設定変更・削除と、他人の依頼には、自動の鍵を出さない |
| CC-RUN-INV-12 | 残ったプロセスを調べられないときに「残り 0」と記録しない。片付いていなければ成功にしない |

## 4. 状態

要求: `reserved → launching → claimed → running → succeeded / failed / cancelled`。
`pending` は、受けた要求を確かめている取引の中だけにあり、表には残らない。鍵を出せなければ `denied`、実行権を渡す前の期限切れは `expired`、渡した後に見えなくなれば `unknown`。

鍵: `issued → bound (claim 済み) → closed`。使わずに切れたら `expired`、止めたら `revoked`。
製品: `starting / ready / degraded / exited` (観測した時刻つき)。片付け: `clean / leftover / unknown`。

`succeeded` は「仕事の実行が終わり、片付いた」という意味で、撮影した画像や常駐サービスの**検収に合格した、という意味ではない**。種類 (`one-shot`・`service`) は分けて記録し、一方の結果をもう一方の合否に数えない。応答の `acceptance` は、人が検収を記録するまで `not_checked`。記録すると `passed`・`failed` になり、`acceptanceDetail` に記録した人・時刻・短い理由が付く (第 9 章)。段ごとの判定そのものは `concordia-cli run-check` (PR #42) が出し、ここは人の結論だけを残す。

`unknown` を片付けるのは人 (第 9 章)。状態は `unknown` のまま、人の結論を横に残す。

## 5. 鍵

### 5.1 発行する条件

次が全部そろったときだけ、要求の予約と同じ取引の中で 1 つ発行する。1 つでも欠ければ `denied` にして、理由を依頼元に返す。

| 条件 | 断る理由 |
|---|---|
| 依頼が本人の仕事 (`requester: owner`) | `not_owner_request` |
| ワークフローが登録されている | `workflow_not_registered` |
| 有効になっている | `workflow_disabled` |
| 定義の版とハッシュが登録と同じ | `workflow_version_mismatch`・`workflow_definition_mismatch` |
| 続けて失敗した数が、登録した上限に達していない | `stopped_after_failures` |
| サービス・操作が登録にある | `operation_out_of_scope` |
| 自動で進めてよい操作である | `needs_human_decision` |
| profile・起動先・入力の欄が登録の範囲に入る | `profile_out_of_scope`・`target_out_of_scope`・`input_out_of_scope` |
| 起動先が登録されていて、鍵の値を LLM に見せずに渡せると人が確かめてある | `target_not_registered`・`target_not_verified` |
| クラウドの起動先なら、操作の登録に委託条件の証拠がある | `not_cloud_eligible` |
| 起動先の使用量の上限に達していない | `usage_limit` |
| 同じ中身の依頼が動いていない | `same_request_active` |
| 同じ中身の依頼に、人が片付けていない `unknown` が無い | `same_request_unknown` |
| 同時に動く数が上限より少ない | `concurrency_limit` |
| その日 (日本時間) に発行した数が上限より少ない | `daily_limit` |

- 同時に動く数には、`unknown` のうち、鍵の期限がまだ来ていない物も数える (まだ動いているかもしれないため)。
- 続けて失敗した数には `failed`・`expired`・`unknown` を数え、`succeeded` で 0 に戻す。人が有効にし直しても 0 に戻る。
- 毎日同じ撮影をするワークフローは、日付などを `input` に入れて、日ごとに違う依頼にする。
- 登録していない依頼を管制カードの承認で 1 件だけ通す道は、この版には無い。いつも `workflow_not_registered`。

### 5.2 縛る値と期限

鍵は、試行・世代・ワークフローの版・サービス・操作・profile・起動先・要求のハッシュ・期限に縛る。

| 期限 | 長さ |
|---|---|
| 発行から、起動役が起動を始めるまで | 15 分 |
| 起動から `claim` まで | 15 分 |
| `claim` の後 | 登録した制限時間 + 片付けの時間 (合わせて 6 時間まで) |
| 報告が途絶えたとみなすまで (リース) | 5 分。鍵の期限は越えない |

### 5.3 値の作り方と渡し方

- 試行の番号は `<世代>.<256 ビットの乱数>`。起動口に渡すのはこれだけで、これだけでは何もできない。**世代を番号に含める**のは、ランナーが `claim` で世代も送る必要があるのに、起動口には番号しか渡さないため。
- 鍵の値は `claim` のときに、Cc の秘密 (`CONCORDIA_SESSION_RUN_SECRET`)・番号・ランナーが作った乱数から HMAC-SHA-256 で計算する。DB に残すのは鍵のハッシュと乱数のハッシュだけなので、同じランナーの送り直しには同じ鍵を返せて、DB だけからは鍵を作れない。
- `claim` には、起動先ごとの**交換用の資格**が要る。提供元の通信の出口で見出しに付ける値で、`claim` 以外には使えない。Cc は作ったときに 1 度だけ値を返し、ハッシュだけを残す。
- `report` と `finish` は、鍵を `authorization: Bearer` で出す。

## 6. 台帳の世代

DB を前の控えに戻すと、もう動かした依頼がまだ動いていないように見える。そこで、世代と通し番号を **DB の外のファイル** (`CONCORDIA_SESSION_RUN_EPOCH_PATH`) にも控える。

1. 起動を左右する書き込み (予約・起動・`claim`・結果・取消・登録の変更) のたびに通し番号を 1 つ進める。ファイルを先に書き、DB を後で確定する。
2. 書き込みの前に、DB とファイルの世代・番号を比べる。違えば「DB が戻された」とみなす。
3. みなしたら、新しい世代を作り、終わっていない要求を全部 `unknown` (理由 `ledger_restored`) にし、台帳を止める。
4. 人が照合を済ませ、`ledger_restored` の `unknown` を全部片付けてから、再開する。自動では再開しない。

- 世代は `e<通し番号>-<64 ビットの乱数>`。大小は比べず、同じかどうかだけを見る。控えを両方失っても、前の世代と同じ値にはならない。
- **ファイルと DB の確定の間で落ちたときも、「戻された」と同じに扱う。** 区別できないので、止まる側に倒す。
- ファイルが無いのに DB に台帳があるとき、ファイルがあるのに DB に台帳が無いときも同じ。両方無いときだけ、最初の台帳として作る。
- ファイルを読めない・書けないときは、何も書かずに 503 で断る。
- ファイルは DB と別のフォルダに置く (DB のフォルダとその下なら起動しない)。**DB と一緒に戻される場所に置くと検出できない。** 機械ごと戻したときは、人が「戻した」と届ける口 (第 9 章) を使う。
- 要求は、重複防止キーを作ったときの世代 `ledgerEpoch` を一緒に送る。依頼元は、キーと世代を組で控えること。送るたびに今の世代を取り直すと、戻した後の二重の実行を防げない。

### 6.1 ANA の `ana_agent_runs.ledger_epoch` とは別の世代

名前は似ているが、数える物が違う。**出どころを 1 つにはしない。**

| | この台帳の `ledgerEpoch` | ANA の `ana_agent_runs.ledger_epoch` |
|---|---|---|
| 表す物 | 台帳の中身の続き具合。DB が前の控えに戻ると変わる | Cc のプロセスの 1 回の起動。起動のたびに乱数で作る |
| Cc の再起動 | **変わらない** (起動済みの試行の `claim`・結果を、再起動の後も受ける) | **変わる** (前の起動で頼んだ作業を「不明」と答える) |
| 控える場所 | DB の外のファイル | 行だけ |

- ANA の値をここで使うと、Cc を再起動するたびに全部が `unknown` になって止まる。ここの値を ANA で使うと、ANA が再起動の後に「不明」と言わなくなる。
- DB のファイルを戻すには Cc を止めて起動し直すので、片方の世代だけが古いまま残ることはない。ANA は起動で必ず変わり、この台帳は起動のときにファイルと比べて変わる。
- 連合のタスク台帳の貸出 (`federation/task_ledger`) とも分ける。あちらは作業者に依頼文を配り、断られた物を別の作業者へ配り直す。ここは 1 度渡した試行を誰にも渡し直さない。

## 7. 依頼元の口

公開側でない、この機械の中のサービスからの直の要求か、管理トークンの付いた要求だけを受ける。画面の AI とクライアントの鍵からは受けない。

- `GET /v1/session-runs/ledger` → `{ok, ledgerEpoch, halted, haltReason, ready, readinessReasons}`。`ready` は既定で有効にしてよい条件 (止まっていない・確認済みの起動先がある・有効なワークフローがある・人の片付けを待つ `unknown` が無い) を全部満たすかで、欠けた理由を `readinessReasons` に全部並べる。管理の一覧の `ledger` にも同じ物が付く
- `POST /v1/session-runs`

```json
{ "schemaVersion": 1, "idempotencyKey": "shot-2026-12-29", "ledgerEpoch": "e1-…", "requester": "owner",
  "workflow": { "id": "studio-shot", "version": "3", "definitionHash": "<SHA-256>" },
  "service": "ergo-studio", "operation": "capture", "profile": "cpu", "target": "claude-a",
  "input": { "date": "2026-12-29" } }
```

応答は `{ok, duplicate, run}`。`run.state` が `denied` なら `run.reason` に理由。同じキーの送り直しは `duplicate: true` で今の状態を返し、何も起こさない。

| 応答 | 意味 |
|---|---|
| 409 `conflict` | 同じキーで中身が違う |
| 409 `stale_epoch` | 古い世代で作ったキー。戻す前に動いたかもしれないので、人が確かめる |
| 409 `ledger_halted` | DB を戻した後で、人の再開を待っている。記録は残さないので、再開の後に同じキーで出せる |

- `GET /v1/session-runs/requests/:id`・`POST /v1/session-runs/requests/:id/cancel`

`input` は文字列・整数・真偽だけ。登録した欄の名前以外は断る。
文字列は 500 バイトまで。操作の登録で `textKeys` に書いた欄だけは、16,384 バイト (日本語で約 5,400 字) まで入る。改行とタブはそのまま届き、ほかの制御文字は断る。長さが合わなければ `input_out_of_scope`、16,384 バイトを超えれば 400。
長い文は、ランナーがファイルにして製品へ渡す (Excubitor の `spec/feature/session-runner.md` の `inputDir`)。`textKeys` は省けて、無ければ今までと同じ。

運営のワークフローの段から出した要求には、`run.workflowAttempt` = `{workflowRunId, nodeId, attempt}` が付く (列は `session_run_requests.workflow_attempt`)。実行の番号、定義の工程の名前、その実行のその工程へ出した働きかけを 1 から数えた番号で、判定の記録を試行ごとに照らすのに使う。

- 番号は Cc の中の運営エンジンだけが付ける。上の本文に書いても断る (外から、別の実行を名乗らせない)。
- 中身の印 (`requestHash`) には入れない。別の実行からでも、同じ仕事は重ねて動かさない。同じキーで番号だけが違えば `conflict`。
- `claim` の答えの `work.workflowAttempt` に同じ物が入る (無ければ `null`)。ランナーはそのまま製品へ渡し、開発ツールの判定の記録に付ける番号になる。ある試行の実行権をあるワーカーへ渡したかには、`Ledger::assigned` が答える。

## 8. 起動役とランナーの口

### 起動役 (`/v1/nexus/*` と同じ、拠点のトークンで名乗る)

起動先ごとに登録した拠点だけが扱える。

- `GET /v1/nexus/session-runs` → 自分が起動してよい予約の一覧 (縛った値を含む。鍵は含まない)
- `POST /v1/nexus/session-runs/launch` → `{ok, granted, reason, claimBy}`。起動口を呼ぶ直前に送る。縛った値を全部送り、1 つでも違えば断る。**許すのは 1 度だけ**で、送り直しは `already_launched`。許されなかったら起動口を呼ばない
- `POST /v1/nexus/session-runs/receipt` → 起動口の返事。`accepted` (受付の番号)・`unknown` (応答を失った)・`refused` (作られていないと分かった)。受付は証拠として残すだけで、実行の許可とは扱わない。`refused` は要求を `failed` にして止める。理由が `usage_limit` なら、起動先への発行も、書いてあった時刻か、人が解くまで止める

### ランナー

- `POST /v1/session-runs/attempts/claim` → `{ok, granted, key, work, leaseExpiresAt, expiresAt}`。製品を始める前に必ず送る。許可が返らなければ、始めずに終わる
- `POST /v1/session-runs/attempts/report` → `{ok, accepted, leaseExpiresAt, cancel}`。`cancel: true` なら止めて片付ける
- `POST /v1/session-runs/attempts/finish` → `{ok, status}`。`accepted`・`duplicate`・`rejected`

`claim` の `describe` (能力) が、登録した `requires` の全部の欄と一字一句同じでなければ、許可を出さない。GPU の要る仕事を CPU だけの環境が取ることも、これで防ぐ。`requires` には実行物の SHA-256 (`executableSha256`) が必ず要る。契約の版 `cc-session-run/1` が違えば断る。

`finish` が `succeeded` と名乗っても、次のときは `failed` と記録する: 製品を始めていない、片付けが `clean` でない、`one-shot` の終了コードが 0 でない、`service` の最後の health の本文が `ok: true` でない (HTTP 200 でも)。

**ランナーの 3 つの口は、公開側からの要求をまだ断る** (403 `not_public`)。交換用の資格を提供元の出口で付ける形を、本物の環境で確かめてから開ける。

`finish` には、答えの文 `answer` を付けてよい。人が読むための写しで、製品が `answer.md` を残した時にランナーが付ける。

```json
"answer": { "text": "…", "bytes": 1234, "cut": false }
"answer": { "problem": "not_text" }
```

- `text` は 65,536 バイトまで (日本語で約 21,800 字)。`bytes` は元のファイルの長さ、`cut` は先頭だけの印。取れなかった時は `problem` (`not_text`・`unreadable`) だけ。
- 結果の印 (ハッシュ) には入れない。先に受けた物が残り、送り直しでは替わらない。文が無くても、取れなくても、仕事の成否は変わらない。
- `finish` の本文は 256 KiB まで、ほかの本文は 64 KiB まで。

成果物そのものを受け取る口 (`artifact`) は無い。GitHub の枝に置いた時だけ、`finish` の `evidence` に場所とコミットを書ける ([run-branch](run-branch.md))。中身は確かめない。ほかの欄は、知らない欄として断る。

## 9. 人の口 (管理トークン)

読む口 `GET /v1/admin/session-runs` は、管理者か公開側でない loopback。書く口は全部、人の証明 (管理トークン) が要る。

- `POST /v1/admin/session-runs/targets` 起動先を登録する。クラウドの起動先の結果をワーカーに取り次がせる時は、`relayWorker` にその名前を書く。交換用の資格を 1 度だけ返す。もう一度登録すると資格を作り直し、確認の印も外れる
- `POST /v1/admin/session-runs/targets/:id/state` 鍵の値を LLM に見せずに渡せると確かめた印を付ける・外す。使用量の上限で止まっていれば、一緒に解く
- `POST /v1/admin/session-runs/workflows` ワークフローの版を登録する。同じ版の中身は変えられない (409 `version_exists`)
- `POST /v1/admin/session-runs/workflows/:id/state` 止める・動かす。止めると、まだ `claim` されていない鍵を取り消し、動いている物には取消を伝える
- `POST /v1/admin/session-runs/requests/:id/resolve` `unknown` の結論を書く
- `POST /v1/admin/session-runs/requests/:id/acceptance` 終わった要求の検収を書く (`{"verdict": "passed"|"failed", "note": "短い理由"}`)。まだ動いている物と、片付けていない `unknown` には書けない (409 `not_finished`)。書き直しは人の訂正として許し、出来事に残す。実行の成否は変えない
- `POST /v1/admin/session-runs/ledger/restored` DB を戻したと届ける
- `POST /v1/admin/session-runs/ledger/resume` 照合が済んだので再開する

### 9.1 答えの文を読む

- 依頼の答え (`run`) と一覧には、文を入れない。欄 `answer` に様子だけ: `{state: "kept"|"expired", bytes, cut}`、`{state: "problem", problem}`、無ければ `null`
- `GET /v1/admin/session-runs/requests/:id/answer` → `{ok, requestId, answer: {state, bytes, cut, text}, evidence}`。残っていなければ 404 `answer_not_kept`
- 読めるのは、組織の管理者と、公開側でない loopback。**画面の AI と、鍵を持つ道具には読ませない** (403 `human_only`)。答えに書かれた指示に、別の AI を従わせないため
- 画面は `/session-runs` (頼んだ仕事)。`?request=<requestId>` で 1 件を開く。文は命令・リンク・HTML として動かさず、ただの文字で出し、GitHub の場所を一緒に出す
- 文は、正しさの証明でも、だれが書いたかの証明でもない (結果の枝に書ける人なら書ける。[run-branch](run-branch.md) の 6 章)

### 9.2 登録の形

ワークフローの登録には次が要る。欠けた欄・知らない欄は断る。

| 欄 | 決まり |
|---|---|
| `contract` | `personal` だけ |
| `ownerWork` | `true` だけ (本人の仕事だと人が名乗る) |
| `limits` | `maxConcurrent`・`maxPerDay`・`maxConsecutiveFailures`。どれも既定値なし |
| `operations[].textKeys` | 省ける。`inputKeys` のうち、500 バイトより長い文を入れてよい欄 (第 7 章) |
| `operations[].kind` | `one-shot` か `service` |
| `operations[].automatic`・`effects` | 自動で進めてよいか。`effects` (`payment`・`publish`・`merge`・`production-change`・`delete`) が 1 つでもあれば `automatic: true` にできない |
| `operations[].eligibility` | [委託条件](cloud-work-eligibility.md) の証拠。大きさ 50,000,000 バイト以下・標準の環境で準備できる・大きい別のリポジトリが要らない、は必ず。負荷と LLM の指示の 2 つは、撮影 (`capture: true`) なら要らない。クラウドへ出さない操作では省ける |

起動先の種類 (`provider`) は `claude-cloud` と `worker` ([各環境のワーカー](session-run-relay.md))。dots (Codex Cloud) は、規約と鍵の渡し方を確かめるまで登録できない。

## 10. 設定

| env | 意味 |
|---|---|
| `CONCORDIA_SESSION_RUNS` | `1` で動かす。既定は切 (口は 503 `session_runs_disabled`)。`CONCORDIA_DB_PATH` と下の 2 つが要り、欠ければ起動しない。`auto` は既定有効化の形で、前提 (DB・32 バイト以上の秘密・DB のフォルダの外の絶対パスの控え) が全部そろったときだけ開き、欠ければ起動を止めず閉じたままにする |
| `CONCORDIA_SESSION_RUN_SECRET` | 鍵を作る秘密 (32 バイト以上)。起動時に読み取って環境から外す。変えると、動いている実行の送り直しに答えられなくなる |
| `CONCORDIA_SESSION_RUN_EPOCH_PATH` | 世代の控えのファイル。DB のフォルダの外の絶対パス (Windows ではドライブから書く) |

表は C++ 版だけの `session_run_*`。TS 版の `cloud-work` の表と記録は読まず、書かない。TS 版の投入の断り (T9a) も変えない。

## 11. 残す期間

終わってから 30 日で、入力の値 (`input`)、答えの文、細かい記録を消す。重複防止キー・ハッシュ・結論は消さない。

## 12. 確かめた範囲

`native/tests/session_runs_*_test.cpp`。口の関数を直に呼び、起動役・起動口・ランナー・製品は偽物。

| 番号 | 試すこと |
|---|---|
| T1 | 起動の応答を捨て、同じキーで 3 回出す → 起動口 1 回、製品の開始 1 回以下 |
| T2 | 同じ試行を 2 つのセッションが同時に `claim` → 許可は 1 つ |
| T3 | `claim` の返事を捨てて送り直す → 同じ許可、開始 1 回 |
| T4 | 予約の前・予約の後・実行中・終了後の控えに DB を戻す → 2 回目の開始が無く、残りは `unknown` |
| T5 | 期限の後に、持ち主と別の持ち主が結果を送る → 持ち主だけ受け、2 度目は重複 |
| T9 | 鍵なし・使用済み・期限切れ・古い世代・縛った値が 1 つだけ違う → 理由付きで断り、開始 0 回 |
| T11 | 範囲の外・版違い・止めた・上限超え → 鍵が出ず、起動口 0 回、理由が依頼元に返る |

まだ確かめていない: 本物の起動口・本物の通信の出口・本物のランナーと製品 (T6〜T8、T10、T12、T13)、公開側からの `claim`、本番の DB。
