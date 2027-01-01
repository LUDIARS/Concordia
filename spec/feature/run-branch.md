---
id: CC-RUN-BRANCH
title: クラウドのセッションの結果を GitHub の枝で戻す道 (C++ 版)
type: feature
service: concordia
domain: execution-worker
status: draft
---

# クラウドのセッションの結果を GitHub の枝で戻す道 (C++ 版)

> 所属ドメイン: [`execution-worker`](../domains/execution-worker.domain.json)。正本の台帳は [台帳](session-runs.md)、同じ PC の口は [ワーカー](execution-worker.md)

もとの決定は 2026-12-30 の「クラウドの結果は GitHub の枝で戻す」。クラウドのセッションのために、こちらの口を外へ開けない。クラウドに資格も鍵も置かない。

**台帳の約束は何も変えない。** ランナーが口に送る 3 つの頼み (`claim`・`report`・`finish`) を、HTTP の代わりに枝で運ぶだけ。

## 1. 登場する物

| 物 | すること |
|---|---|
| ランナー (Excubitor、クラウドの中) | 実行ファイルを測り、頼みを枝に書き、答えを読む。許しが出るまで製品を始めない |
| 取り次ぎ役 (Nexus の起動役、本社 PC) | 枝を見て、頼みを同じ PC のワーカーへ渡し、答えを隣の枝に書く。決めることは無い |
| ワーカー用 Cc (同じ PC) | 起動先の交換用の資格を付けて管制へ渡す。結果を預かる |
| 管制の台帳 | いつもと同じ |

## 2. 枝 (契約 `cc-run-branch/1`)

`<h>` は試行の番号の SHA-256 (小文字の 16 進 64 桁)。

| 枝 | 書く物 | 中身 |
|---|---|---|
| `claude/run-<h>` | ランナーだけ | `run.json` (頼み) |
| `claude/run-<h>-cc` | 取り次ぎ役だけ | `run.json` (答え) |
| `claude/run-<h>-files` | ランナーだけ。1 回 | 製品が作ったファイル |

どれも、リポジトリの履歴とつながらない枝で、上に積むだけ。**強制の push はしない。** 先に始めた物が居れば、後から来た同じ試行のランナーは最初の push で断られ、何も始めずに終わる。

```json
{ "contract": "cc-run-branch/1", "attemptId": "e1-….…",
  "claim":  { "seq": 1, "body": { … } },
  "report": { "seq": 7, "body": { … } },
  "finish": { "seq": 1, "body": { … }, "files": { "ref": "claude/run-<h>-files", "commit": "…", "count": 3 } } }
```

```json
{ "contract": "cc-run-branch/1", "attemptId": "e1-….…",
  "claim":  { "seq": 1, "status": 200, "body": { "ok": true, "granted": true, "work": { … } } } }
```

- 頼みは種類ごとに最後の 1 つだけ。中身が変われば `seq` を 1 つ進める。`body` は台帳の口の本文と同じ形で、`nonce` だけを書かない。
- 答えは、その `seq` に対する口の番号と本文。**`key` は消して書く。**
- `run.json` は 256 KiB まで。形・番号・名前の合わない枝には、取り次ぎ役は触らない。

## 3. 守ること

| ID | 守ること |
|---|---|
| CC-RUN-BRANCH-01 | 枝に、鍵・交換用の資格・拠点のトークン・乱数を書かない。乱数は取り次ぎ役が、拠点のトークンと番号から作る |
| CC-RUN-BRANCH-02 | 取り次ぐのは、その PC のワーカーが起動の許しを渡した試行だけ。ほかの試行の枝には、断りも書かない (別の PC の取り次ぎを邪魔しない) |
| CC-RUN-BRANCH-03 | 取り次ぎ役は控えを持たない。上がり直したら、枝とワーカーの控えから続ける。同じ頼みを 2 度渡しても、台帳は 1 度しか数えない |
| CC-RUN-BRANCH-04 | 届かないことを、断りと読まない。管制・ワーカー・GitHub のどれに届かなくても、答えを書かずに次に渡し直す |
| CC-RUN-BRANCH-05 | 結果は、枝に置けた時から GitHub に残る。ランナーは 1 分まで答えを待ち、無ければ「預かった」(202) と同じに扱って終わってよい |
| CC-RUN-BRANCH-06 | 結果を置いた枝とコミットを、台帳に `evidence` として残す |

**報告は待たない。** ランナーは報告を書いたら製品を見に戻り、取り消しは次の報告の時に読む。報告の間は既定 60 秒 (台帳は 5 分まで待つ)。

**鍵を失った時。** 取り次ぎ役が上がり直すと、鍵は同じ乱数で聞き直す。台帳がもう `unknown` にしていれば聞き直せないので、報告には答えず (断ると製品が止まる)、結果だけを乱数で名乗って届ける。ワーカーはそれを自分の名前で届ける (`recover`)。

## 4. 管制とワーカーに足した物

- 起動先の登録に `relayWorker` (クラウドの起動先だけ)。ここに書いたワーカーだけが、その起動先の結果を自分の名前で届けられる。
- ワーカーの設定に `CONCORDIA_WORKER_TARGET_CREDENTIALS` (`起動先=資格,起動先=資格`)。
- ワーカーの口の `finish` は、鍵の代わりに、実行権を聞いた時の乱数でもよい。
- `finish` に `evidence` (`repository`・`ref`・`commit`、`files` か `filesProblem`)。台帳は形だけを見て残し、依頼の答えに載せる。`acceptance` は `not_checked` のまま。

## 5. ファイル

製品の登録 (`runner.json`) に `filesDir` があれば、試行ごとの新しいフォルダを作って `{filesDir}` で渡す。終わったら、中の普通のファイルを 1 つの枝に置く。
100 件・合わせて 50 MB まで。リンク、変わった字の名前、多すぎる・大きすぎる物があれば 1 つも送らず、`filesProblem` に理由 (`none`・`too_many`・`too_large`・`unusable_name`・`unreadable`・`not_pushed`) を書く。結果は送る。

`answer.md` があれば、その文も `finish` の `body.answer` に入れて運ぶ ([台帳](session-runs.md) の 8 章)。取り次ぎ役は中を見ずに渡す。だから答えの文は、頼みの枝とファイルの枝の両方に載る。

## 6. 分かっている限り

- **リポジトリに push できる人とその AI は、枝を書ける。** 結果を書いたのがランナーか、セッションの AI かは見分けられない。だから人か検収が後で見る軽い仕事だけに使い、`evidence` を証明と扱わない。
- 入力の値・結果・ファイルは、リポジトリを読める人に見える。非公開のリポジトリを使う。起動役の設定に `private` と書いて公開のリポジトリを指すと、起動役は始まらない。
- 仕事ごとに枝が 2〜3 本増える。自動では消さない。
- 取り消しが伝わるまで、報告の間 (既定 60 秒) の 2 回分ほどかかる。
- GitHub に 5 分より長く届かなければ `unknown` になり、つながってから結果が入る。

## 7. 確かめた範囲

- `native/tests/session_runs_flow_test.cpp`・`native/tests/worker/desk_test.cpp`・`native/tests/chain/run_relay_test.cpp`: 足した欄・設定・名乗り
- Nexus の `session_runs_courier_test.cpp`、Excubitor の `session_run_branch_test.cpp`: 本物の git と、同じ PC の中の置き場
- `native/tests/e2e/session_run_loop.mjs` の `branch_result`・`branch_cut`・`branch_github_down`・`branch_cancel`: 5 つの実行ファイルをつないだ通し

まだ確かめていない: 本物の GitHub、本物のクラウドのセッション、本社 PC、Windows。
