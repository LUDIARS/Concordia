---
id: CC-SESSION-RUN-RELAY
title: 管制の台帳と各環境のワーカーをつなぐ取り次ぎ (C++ 版)
type: feature
service: concordia
domain: session-runs
status: draft
---

# 管制の台帳と各環境のワーカーをつなぐ取り次ぎ (C++ 版)

> 所属ドメイン: [`session-runs`](../domains/session-runs.domain.json)、運び方は [`service-chain`](../domains/service-chain.domain.json)

[台帳](session-runs.md) は管制の Cc に 1 つだけある。仕事を動かす PC は別の場所にあるので、その PC に**ワーカー用 Cc** (別のプログラム `concordia-worker`) を置く。
ここは管制の側と、2 つの間の約束。ワーカーの側は [execution-worker](execution-worker.md)。
もとの決定は 2026-12-30 の「AWS Cc→各環境のワーカー→実行→結果返却を自動で閉じる結合が残っている」と「Nexusへの取次であっています」。

```
依頼元 ─▶ 管制の Cc (台帳) ◀─ サービス間の通信 (wss、両側の証明書) ─ ワーカー用 Cc ◀─ 同じ PC の中だけの口 ─ Nexus (起動役)
                                                                              ◀─ 同じ PC の中だけの口 ─ ランナー ─▶ 製品
```

- ワーカーは AI も製品も動かさない。台帳の判断もしない。止めても、動いている仕事と台帳は変わらない。
- 起動・受付・実行権・報告の送り直しは、元の送り手 (Nexus・ランナー) がする。結果だけは、預かったワーカーも届ける。

## 1. 受ける条件

`CONCORDIA_WORKER_LISTEN` と `CONCORDIA_WORKERS` があるときだけ、管制はワーカーを受ける。無ければ今までの Cc と同じ。

## 2. 管制の側

別の PC からの接続では、下の 2 つの操作だけを受ける。ほかの操作 (委託など) は今までどおり同じ PC からだけ。

| 操作 | 番号 | 中身 |
|---|---|---|
| 起動役の取り次ぎ | `0x0c10` | `{call: reserved か launch か receipt, site, token, body}` |
| ランナーの取り次ぎ | `0x0c11` | `{call: claim か report か finish, proof, body}`、`{call: recover, proof: "", body}` |
| 状態の写し | `0x0c12` (仮) | `{body}`。権限は `state:put` ([状態の写し](state-mirror.md)) |
| 判定の記録 | `0x0c13` (仮) | `{body}`。権限は `harness:put` ([ワーカー](execution-worker.md) 第 6 章) |

答えは `{status, body}` (HTTP の口と同じ番号と本文)。契約の版は 1、断りの番号は [委託](../interface/delegation-service.md) と同じ表。

確かめる順は次のとおり。

1. 相手の証明書が、Cernere の一覧にあるそのサービスの物か (ほかのサービス間の通信と同じ)
2. そのサービスが `CONCORDIA_WORKERS` にあり、その操作の権限 (起動役とランナーの取り次ぎは `session-run:relay`) を持つか
3. 拠点が、そのワーカーに任せた物か。違えば 403 `site_not_allowed`。ある PC から漏れたトークンや資格を、別の PC から使わせない
4. 拠点のトークン、交換用の資格、鍵 (台帳の決まりのまま)
5. 起動の許し (`launch`) と実行権 (`claim`) は、管制と Cernere のセッションが今開いている時だけ。閉じていれば 503 `waiting_for_authority` で、台帳は動かさない

`recover` は、ワーカーが預かった結果を届ける呼び出し (本文は `finish` と同じ)。ランナーはもう居ないので、鍵の代わりに 1 の相手の名前で確かめる。
起動先の `provider` が `worker`、`environmentId` がその名前で、実行権を渡し終えた試行だけを受ける。違えば 401。台帳には `finish_by_worker` と残す。

`GET /v1/admin/session-runs` の `workers` に、ワーカーの名前・任せた拠点・最後に届いた時刻を出す。最後に届いた時刻だけで、今つながっているとは言わない。

## 3. 起動先の種類

起動先の `provider` は 2 つ。

| `provider` | 動く場所 | `environmentId` | 委託条件 (`eligibility`) |
|---|---|---|---|
| `claude-cloud` | クラウドのセッション | クラウドの環境の番号 | 登録に無ければ `not_cloud_eligible` で断る |
| `worker` | ワーカー用 Cc のある環境 | ワーカーの名前 | 要らない (クラウドへ出すための条件なので) |

`eligibility` は登録で省ける。書いた物は今までどおり全部の条件を確かめる。前に作った表の起動先は、全部 `claude-cloud` として読む。

## 4. 設定

管制 (`CONCORDIA_SERVICE_LINK=1`・`CONCORDIA_SESSION_RUNS=1`・`CONCORDIA_FEDERATION_LISTEN=1` も要る):

| env | 意味 |
|---|---|
| `CONCORDIA_WORKER_LISTEN` | 待ち受ける `<番地>:<port>`。loopback か Tailscale の数字の番地だけ |
| `CONCORDIA_WORKERS` | `[{"service":"concordia_worker_…","sites":["…"]}]`。1 つの拠点は 1 つのワーカーだけ |

ワーカーの側の設定は [execution-worker](execution-worker.md) 第 4 章。

片方だけ・形が違うなら、名前だけを書いて起動しない。

## 5. 確かめた範囲

- `native/tests/chain/run_relay_test.cpp`: 管制とワーカーを本物の接続 (127.0.0.1 の wss) でつなぎ、本物の台帳で予約から結果まで。任せていない拠点と資格、外した権限、管制の再起動の後の続き。Cernere・起動役・ランナーは偽物

- `native/tests/e2e/session_run_loop.mjs`: 管制 (`concordia`)・ワーカー (`concordia-worker`)・起動役 (Nexus の `nexus-launcher`)・ランナー (Excubitor の `excubitor-session-runner`) を、本物の実行ファイルのまま別のプロセスで動かす通しの試験。手で動かす (CTest には無い。使い方はファイルの頭)。
  Cernere・製品・Claude Code の CLI と端末・提供元の通信の出口は偽物。同じ PC の中だけで、Linux だけ

| 筋書き | 確かめること |
|---|---|
| `normal` | 依頼から結果まで。失敗した仕事は `failed`。同じ依頼の送り直しでは動かない。秘密が製品の環境とログに出ない |
| `lost_answers` | 受付・許し・結果の返事を捨てても製品は 1 回。起動の許しの返事を捨てると 0 回 |
| `cut_line` | ワーカーと管制の間が切れている間に仕事が終わっても、つながり直した後に結果が入る |
| `restarts` | 仕事の途中で起動役・ワーカー・管制を強制終了しても、仕事は続き、結果が入る |
| `kept_result` | 管制が居ない間に終わった仕事の結果をワーカーが預かり、ワーカーを強制終了しても、上げ直した後に届く |
| `doubles` | 起動役 2 つでも製品は 1 回。同じ番号のランナーは許しが出ない |
| `cancel`・`leftover` | 取消と、製品が残した子の片付け |
| `cloud_cli` | 起動役が窓を 1 つ開いて CLI を 1 回呼び、その先のランナーの結果が入る |
| `branch_result` | クラウドの結果が GitHub の枝で戻る ([run-branch](run-branch.md))。同じ番号のランナーが 2 つ始まっても製品は 1 回。枝の履歴に鍵・資格・トークンが無い |
| `branch_cut`・`branch_github_down` | 起動役か GitHub が居ない間に終わった仕事の結果が、後から入る |
| `branch_cancel` | 取消が枝で伝わり、製品が止まる |
| (全部の場面) | ワーカーの TCP の待受が 0 |
| `runner_killed` (`--slow`) | ランナーを強制終了すると製品も止まり、5 分で `unknown` になる |

まだ確かめていない: 本物のクラウドのセッション、別の PC の間の通信、本物の Cernere の登録、AWS の上の管制。
