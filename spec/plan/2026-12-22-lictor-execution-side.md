---
type: plan
title: "Concordia の実行側の移し先 — 起動は Nexus、セッションごとの実行は Lictor (設計案)"
service: concordia
domain: governance
status: draft
tags:
  - design
  - lictor
  - nexus
  - migration
related:
  - plan/2026-12-09-hq-review-and-distribution-only.md
  - plan/2026-12-14-nexus-split.md
  - plan/2026-12-14-operating-modes.md
  - plan/2026-12-19-unattended-launch-and-owner-ticket.md
  - plan/tasks/2026-12-19-nexus-missing-parts.md
  - design/service-relay.md
  - feature/personal-contract-auto-stop.md
  - feature/implementation-worktree.md
updated: 2026-12-23
---

# Concordia の実行側の移し先

## この文書について

- Concordia (Cc) が自分で行っている「実行」(セッションの起動、作業フォルダの作成、サービスの操作、単発の推論、停止) を、どこへ、どの順で移すかの設計案。LLM が書いた draft で、下の「決まったこと」と、区分が「決定」のもの以外は持ち主の承認を得ていない。
- 2026-12-22 に持ち主が「これつづきやる」と述べ、12-10 の提案の続きとして書いた。
- コードと文書を読んで書いた。ビルド・テスト・本社 PC での確認はしていない。読んだ版は Concordia 82e293a1 (12-23)、Cernere d5ad123 (12-22)、Lictor d549525 (12-20)、Nexus ee61ca5 (12-19)、Lapilli 33c28e7 (12-22)。Concordia の C++ 版は、GitHub の枝 `feat/cpp-rewrite` (P7h まで) のコードと計画 (`spec/plan/2026-12-14-cpp-rewrite.md`。main には無い)、手元の枝 `feat/cpp-p7i-p8` (e8a39049c まで) の作業記録を読んだ。
- 持ち主に聞いた 7 つの判断はすべて決まった (12-22〜23)。「案」と書いた細部は、段ごとの着手の前に確かめる。
- 実装の指示書ではない。着手は段ごとに決める。

## 結論

1. 12-10 の案の 3 段目「起動役を常駐の Lictor にする」は、Nexus の段 N3 に置き換える。12-14 の決定 (マシンごとに Nexus 1 つ、その下に Lictor N 個、Lictor に常駐は足さない) とぶつかるため。
2. Lictor が新しく引き受けるのは「そのセッションのための実行」だけにする。worktree の操作 (口は実装済み) と、サービスの起動・停止・再起動の 2 つ。
3. 起動、停止と回収、個人契約の単発の推論は Nexus が持つ。委託と起動の提案は Concordia の台帳で受け、起動は Nexus が行う。カードは Concordia が管理する。
4. Concordia の今の TypeScript 版は大きく書き換えない。受け皿を先に作り、呼ぶ側を移し、最後に C++ 版への入れ替えで実行コードごと外す。
5. C++ 版の今の台帳のままでは、委託を受けられない。台帳に足すものは下の「5. 委託と起動の提案」に挙げた。ソロモードには、連合とは別に台帳を立てる (判断6)。
6. カードに答えた人が本人かの確認は、Concordia が行う。C++ 版には、Nexus から来た判断カードについてその実装がある。実装カードからの新しい起動では、同じ PC の Concordia が本人と確かめた承認を、Nexus がそのまま信じる (判断7)。

## 決まったこと (2026-12-22〜23)

| # | 決定 | 持ち主の言葉 |
|---|---|---|
| 判断1 | 起動役は、常駐の Lictor ではなく Nexus (段 N3)。券のある起動は Lictor の対話セッションで動かせる | 「1ひれでいいよ」(「それでいいよ」と読んだ) |
| 判断2 | TypeScript 版の実行コードは書き換えず、C++ 版への入れ替えで外す | 「C++にするよ、はずすよ」 |
| 判断3 | Lictor の登録先を Nexus に移し、テスト宣言とローカル PR は Concordia に残す | 「それでいいよ」 |
| 判断4 | 委託の起動・ひな形・走行記録を Nexus に移す | 「それでいいよ」 |
| 判断5 | 委託と起動の提案は Concordia のタスク台帳で受ける (この文書の推奨は Nexus だった) | 「Concordia の台帳で受ける」 |
| 判断6 | ソロモードの Concordia にも、持ち主自身の Nexus だけをつなぐ台帳を立てる | 「ソロにも台帳を立てる」 |
| 判断7 | 実装カードの起動は、同じ PC の Concordia が本人と確かめた承認を、Nexus がそのまま信じる | 「信じてよい」 |
| 原則 | カードは Concordia が管理する。判断カードの答えは Concordia と台帳で受ける | 「カードはCcが管理するることにしてる」「判断カードはCcと台帳で受ける実装のはず」 |

判断4 と判断5 は次のように両立させる (この文書の読み)。受け付け・順番・配り先・承認は Concordia の台帳、受けたあとの起動・ひな形・走行の記録は Nexus。

あわせて「いまCcのC++化でその辺も併せて変えてるからそれに合わせて」との指示を受け、C++ 版の計画と突き合わせて直した。

### 判断7 で緩める所と、残る危険

`2026-12-14-nexus-split.md` 第 1 章は「Cc → Nexus へ AI を動かす指令は出さない」としている。Concordia が乗っ取られても持ち主の個人契約が動かないようにするため。判断7 で、次の 3 つをすべて満たすときだけ例外にする。

1. 持ち主が実装カードで「実行」を押した起動である。
2. 同じ PC の Concordia の台帳から、loopback で届いた。
3. 承認の記録が、「起動の提案の流れ」に挙げた照合に通る。

ほかの経路は緩めない。

| 経路 | 扱い |
|---|---|
| 委託 | Concordia の言葉では動かさない。Nexus に残した控えと、親の券で決まる |
| 判断カードの答え | 動いている走行を続けるためだけに使う。新しい起動には使わない |
| 別の PC の Concordia・連合 | 渡すのは提案まで。承認は、動かす PC の Concordia で行う |
| Concordia の自動の処理 | 承認の記録を作れない。記録の無い起動の提案は Nexus が断る |

**残る危険:** 承認の記録は Concordia が書く。照合で防げるのは、他のプロセスからの依頼、内容の取り違え、二重の起動まで。Concordia が乗っ取られると記録ごと偽れるので、持ち主の個人契約で起動できてしまう。持ち主はこれを承知で判断7 を決めた。

被害を小さくする決まり (案):

- 起動できるプロジェクトは、Nexus の設定 `projects` にあるものだけ。同時に動かす数の上限も Nexus が守る。
- Nexus は、承認で起動した走行に `proposal_id` と承認した人を残す。Concordia の記録が消えても、Nexus だけで追える。
- Nexus の設定に、実装カードからの起動を止める切り替えを置く。Concordia からは変えられない。

## 経緯

| 日付 | こと |
|---|---|
| 12-10 | 3 段の案を出した。(1) Lictor の sidecar に実行役の API を足す。(2) Concordia の実行コードをその呼び出しに置き換える。(3) 起動を PC ごとの常駐の Lictor に移す。進めてよいかの答えは出ていなかった |
| 12-10 | Lictor に `/v1/worktree` が入った。(1) の一部にあたる |
| 12-14 | 持ち主の決定: マシンごとに Nexus 1 つ、その下で Lictor を N 個。C++ 版 Concordia について「Nexusにある分は機能的に消して良い」 |
| 12-19 | 役割の分担の決定: Excubitor はサービスの起動、Concordia はタスクの進捗、Nexus はエージェントの起動と管理、Revisor は PR |
| 12-22 | 持ち主の発言:「それぞれバラバラに出来るというか適切なばしょがあるんじゃない？」「Actioとセッションの紐付けはやめる」「Actioから起動するモードは残す」 |
| 12-22 | 判断1〜4 の決定。C++ 版に合わせる指示 |
| 12-22 | 判断5 の決定 (Concordia の台帳で受ける) と、カードは Concordia が管理するという原則 |
| 12-22 | 別のセッションでサービス中継の設計 (`spec/design/service-relay.md`) が main に入った。持ち主の決定「やっぱCc-Crで実行者のトークンを必須とする」「ソロ稼働でCrない時はloopback前提で無視」 |
| 12-22 | 判断6 の決定 (ソロにも台帳を立てる)。判断カードの実装を確かめる指示 |
| 12-23 | 判断7 の決定 (実装カードの承認は Concordia の確認を信じる)。7 つの判断がそろった |

### 決まっていることと、この文書の案

| 項目 | 区分 |
|---|---|
| マシンごとに Nexus 1 つ、Lictor N 個。Lictor に常駐モードは足さない | 決定 (12-14) |
| 起動とエージェントの管理は Nexus | 決定 (12-19) |
| 券のある起動は Lictor の対話セッションで動かせる | 決定 (12-22、判断1) |
| Actio とセッションの紐付けをやめる | 決定 (12-22) |
| 下の「処理ごとの移し先」の表 | この文書の案 |
| Lictor の登録先は Nexus、委託の起動は Nexus | 決定 (12-22、判断3・4) |
| 委託と起動の提案は Concordia の台帳で受ける。カードは Concordia が管理する | 決定 (12-22、判断5) |
| 台帳に足すもの、控えによる照合、記録の分け方 | この文書の案 |
| ソロモードにも台帳を立てる | 決定 (12-22、判断6) |
| 実装カードの起動は、同じ PC の Concordia の本人確認を Nexus が信じる | 決定 (12-23、判断7) |
| 承認の記録の照合と、被害を小さくする決まり | この文書の案 |

### この設計の外に残る判断

どれも、答えが無くてもこの設計は変わらない。

| 残る判断 | 決める時 |
|---|---|
| 他人がきっかけの入力を、動いている Lictor のセッションへ通すか (「関所の出し直し」) | 移行とは別に決められる |
| PR に Actio のタスクの参照 (`task_ref`) を渡し、マージで完了にするか | L6 の (b) の前。無くても起動はできる |
| 常駐の子プロセスを扱う部品を Lapilli に足すか、Nexus に持つか | N1 の着手の前 |

## C++ 版 Concordia との突き合わせ

C++ 版は「Concordia は LLM のセッションを起こさない」を前提にしていて、向きはこの文書と同じ。違いと、合わせて直した点は次のとおり。

| 項目 | C++ 版の今 | この文書で合わせたこと |
|---|---|---|
| セッションの起動・停止・委託・実装用の道具 | 移さない。起動・停止・委託・起動の提案の口は理由付きの 404 (`not_ported`) を返す | 判断2 のとおり。入れ替えで外れる |
| `/v1/sessions*` | 今は 404。空の応答に変える予定 | 登録 (POST) は成功に見えてはいけない。`NEXUS_*` の無い Lictor は、入れ替えのあと Concordia なしと同じ動きになる |
| セッションの一覧 (`/v1/monitor`、`/v1/control/sessions`) | Nexus の観測から作る (決定 49)。未着手 | L4 で Nexus が観測を送る |
| 観測・カード・回答 (`/v1/nexus/*`) | 受け口は済み。Nexus が拠点のトークンで名乗り、回答は Nexus が取りに行く | 口はこのまま使う。カードを閉じる決まりだけ変える (「カードの管理」) |
| テスト宣言 (`/v1/testing/*`) | 済み。書く口は `CONCORDIA_WORKFLOW_TEST_ENABLED=1` が要る。競合の知らせは管制チャンネルとカードに出る | Lictor の手順と受け入れ条件に入れた |
| 動作確認の起動・停止 (`/v1/confirm/*`、`/ex-run`、`/ex-reboot`) | Concordia が Excubitor を呼ぶ形で残る | 移さない。Lictor が持つのは、セッションからの操作だけ |
| ローカル PR (`/v1/prs/local/direct`) | 済み。Lictor が今送っている項目をそのまま受ける | 変更なし |
| Revisor の知らせ (`/v1/revisor/notices`) | 受け口は済み。Revisor の側の送り手が無い | L5 の前提に足した |
| 仕事の配分 | タスク台帳から拠点のランナーへ配る。個人の拠点は個人契約 (決定 24) | Gen5 の実装はこの道を使う。Nexus の D1 を L3 に早めた |
| 委託・起動の提案 | 「連合のタスク台帳 (P9)」。口はまだ無い (理由付きの 404) | 判断5 のとおり台帳で受ける。`launch_proposals` を C++ 版へ移す作業は計画の第 6 章で判断待ちだったが、判断5 により要るものになる (この文書の読み) |

C++ 版の進み (12-22 時点の作業記録): P7k まで済み、P8 は途中、P9 は未着手、P10 (本番の入れ替え) は持ち主の指示待ち。枝は本社 PC の中だけにあり、GitHub には出ていない。

## 処理ごとの移し先

| # | 処理 | 今の場所 (Concordia) | 移し先 | 理由 |
|---|---|---|---|---|
| 1 | セッションの起動 | `src/control/spawner.ts`、`lictor-launcher.ts` | Nexus (N3) | 起動の前には Lictor がまだ居ない。券と同時実行数の上限も起動する側に要る |
| 2 | 委託の起動 | `src/delegation/launcher.ts`、`service.ts` | 受け付けは Concordia の台帳、起動は Nexus (N3 の上に足す。判断4・5) | 起動の中身は 1 と同じ。台帳から来ても、券の確認は Nexus が自分で行う |
| 3 | 個人契約の単発の推論 | `src/gen5-flow/adapters/calliope-personal-one-shot.ts`、`src/chores/cli.ts`、`src/federation/inquiry-runner.ts` | Nexus (起動の部品 `Nexus::one_shot` は実装済み。使う口はまだ無い) | 契約の扱いを 1 か所にする |
| 4 | Concordia 自身の判断のための推論 (組織の鍵) | `src/rules/claude-runner.ts` | この移行では動かさない | 個人の Nexus に組織の鍵を置かない。C++ 版は組織の鍵で LLM を使う作業を持たず、組織の専用ランナーへ出す計画 |
| 5 | 動いているセッションの worktree | `src/implementation-tools/worktree.ts` | Lictor `/v1/worktree` (実装済み) | 作業するセッションの手元で完結し、Concordia が止まっていても使える |
| 6 | 起動の前に要る worktree | `src/control/spawn-target.ts` | Nexus から Structor を直接呼ぶ | この時点では sidecar が無い |
| 7 | サービスの起動・停止・再起動 | `implementation-tools/service.ts` の `controlService` | 手順は Lictor、テスト宣言の台帳は Concordia | 操作はセッションの作業。台帳は PC 内の全セッションで 1 つでないと競合が見えない |
| 8 | セッションの停止と残りの回収 | `src/control/stop-session.ts`、`lost-session-process-reaper.ts` | 終了の依頼は Lictor、強制停止と回収は Nexus | 起動した側だけが、自分の子かどうかを確かめられる |
| 9 | 作業中のセッションの状態、モデルの切り替え、入力 | sidecar への中継 (`src/control/lictor-proxy.ts`) | Lictor (実装済み)。呼ぶ側が Nexus に変わる | 口は揃っている |

ローカル PR の提出 (`POST /v1/prs/local/direct`)、テスト宣言 (`/v1/testing/*`)、プロジェクトコードは Concordia に残る。C++ 版にもある (プロジェクトコードの書き込みは P8 の残り)。

### 起動の呼び出し元

`spawnSession` は 10 か所以上から呼ばれている。全部は移さない。

| 呼び出し元 | 扱い |
|---|---|
| 委託 | Concordia の台帳で受け、Nexus が起動する |
| 実装カードの実行 (`launch-proposals/owner-ticket-launch-adapter.ts`) | 提案とカードは Concordia に残る。「実行」を押すと台帳に入り、Nexus が起動する |
| 管理画面からの起動 (`/v1/admin/spawn-session`) | 実装カード (`owner-task`) を作ってすぐ実行する形に変え、台帳を通す |
| Actio からの起動 | 残す (12-22 の決定)。同じく `owner-task` として台帳を通す。タスクの参照は Concordia が持つ |
| 後継セッション (`launch-brief/successor-spawn.ts`) | Nexus の中で行う。同じ仕事の続きは新しい起動に数えない (12-19 の計画) ので、台帳を通さない |
| dots からの指示 | N4 の MCP で Nexus へ直接届く。12-19 の「MCP繋ぐでOK」の経路で、提案ではないので台帳を通さない (読み)。観測は Concordia に出る |
| 経営・窓口・Conflux・エラーの自動修正 (`management/`・`desk/`・`conflux/`・`control/error-fix.ts`) | 移さない。他人または自動の起点として今も個人契約では断られており、C++ 版への入れ替えで外れる |
| 雑務 (`chores/`)、Slack からの起動 | 入れ替えで外れる。持ち主の操作で使い続けるものがあれば、Nexus への依頼に変える |
| Gen5 の実装 | 移さない。C++ 版は台帳に出し、拠点の `nexus-runner` が引き受ける。個人の拠点には個人契約で配るので、Nexus の D1 が済むまで配られない |

## API の形

### 1. Lictor: サービスの操作

パスと要求は今のまま使う。今は Concordia へ転送しているだけなので、中身を Lictor に移す。呼ぶ側 (`lictor cli`) は変わらない。

```
POST /v1/implementation-tools/service
{ "service_code": "Rv", "action": "start" | "stop" | "restart", "note": "..." }

200 { "ok": true,  "control": {...}, "claim": "released" | "release_failed" | "unrecorded" }
200 { "ok": false, "reason": "testing_claim_conflict", "conflicts": [...] }
200 { "ok": false, "reason": "testing_claim_unavailable" }
200 { "ok": false, "reason": "excubitor_unreachable" | "service_not_found" | "excubitor_failed", "claim": "..." }
```

`claim` と、最後の 2 行の `reason` は新しく足す。

手順:

1. Concordia の `POST /v1/testing/claim` で宣言する。ブランチも送る (C++ 版はセッションから補わない)。
2. 競合があれば自分の宣言を外し、操作せずに返す。
3. Excubitor の `POST /api/v1/services/{code}/control` を呼ぶ。待ちは今と同じ 120 秒。監査用の `x-concordia-actor` には `lictor:{session id}` を入れる。
4. 成功・失敗・例外のどれでも宣言を外す。

決めておくこと (案):

- **Concordia が止まっているとき:** `start` だけは宣言なしで通し、`claim: "unrecorded"` を返す。`stop` と `restart` は断る。止まった Concordia 自身を起こせるようにするため。
- **Concordia 自身を再起動するとき:** 手順 4 の相手がいない時間がある。30 秒まで再試行し、だめなら `release_failed` を返す。残った宣言は 60 分で切れる。
- **競合の知らせ:** 今の `controlService` は黙って断る。`/v1/testing/claim` を通すと知らせが出る。TS 版は競合した両方のセッションへ、C++ 版は Discord の管制チャンネルとカードへ出す。相手のセッションには届かないので、`lictor cli` の応答に競合の相手を必ず出す。
- **宣言の口が切られているとき:** C++ 版は設定が無いと 409 `workflow_disabled` を返す。`testing_claim_unavailable` として断り、入れ替えの手順に設定を入れる。

### 2. Lictor と Nexus: worktree

Lictor の `/v1/worktree` は今のまま使う (`add` / `remove` / `prune` / `link-deps` / `branch-remove`)。Nexus も同じ要求と応答の形で Structor を呼ぶ。

今の `createImplementationWorktree` がしていて、Structor に無いものは次の 3 つ。

| 今していること | 移したあと |
|---|---|
| 予約の記録 (どのセッションがどのブランチを持つか。応答が失われたあとの再送に使う) | Nexus の DB に持つ。Structor は同じ名前のブランチがあると `branch_exists` で断るので、再送のときは記録と照合して同じ作業フォルダを返す |
| エージェントの設定の写し (`.claude`・`.codex`・`.mcp.json` など) と、プロジェクトのメモリの写し | Structor に操作 `worktree prepare` を 1 つ足し、Lictor と Nexus の両方から使う。無いものだけを写し、既存は上書きしない |
| Actio の登録の確認 | 外す。12-22 の「Actioとセッションの紐付けはやめる」に合わせる |

L2 の間は Nexus の DB がまだ無い。Lictor からの `add` は予約を持たず、再送で `branch_exists` が返ったら、作業フォルダの状態を読んで確かめる。

作業フォルダの場所は Nexus の設定 `projects` から決める。呼び出し側からパスは受けない (N3・N4 の決まりと同じ)。

待ち時間に注意が要る。Lictor は Structor を 180 秒待つが、Concordia から sidecar を呼ぶ既定の待ちは 10 秒、Structor の中の git は 10 分まで待つ。呼ぶ側は 180 秒より長く待ち、時間切れなら再送せず、状態を読んで確かめる。

### 3. Nexus: セッションの起動

口は N4 の MCP の道具 (`nexus_start_commander` / `nexus_list_sessions` / `nexus_send_input` / `nexus_stop_session`)。新しい HTTP の口は作らない。中の use case に、委託のための項目を足す。

```
launch {
  request_id, ticket_id, project, provider, prompt,
  branch?, model?, effort?,
  task_id?,                            // 台帳から来たとき
  parent_session_id?, call_name?,      // 委託のとき
  proposal_id?, task_ref?              // 実装カード、Actio から起動したとき
} -> { session_id, spawn_id, replayed }
```

- 委託は、親のセッションを立てた券の番号を引き継ぐ。引き継ぎは Nexus の中だけで行い、券の番号は Concordia に渡さない。親が Nexus の記録に無い、または親に券が無いときは断る。N2 の「使用済みの券で 2 回目の起動はできない」とぶつからないよう、「券を使う起動」と「親から引き継ぐ起動」を別の記録にする (案。N2 の表に `parent_session_id` を足す)。
- `task_ref` は Actio のタスクの参照で、セッションとは結び付けない。PR に渡し、マージのときに Concordia がタスクを完了にするために使う。12-22 に別のセッションで出た案で、持ち主の答えはまだ無い。
- 同じ `request_id` の再送には、最初の結果を返す。
- 委託と起動の提案は、台帳からの貸出を受けてこの use case を呼ぶ。Gen5 などの仕事は今の `nexus-runner` の作業 (`claude -p`) のままで、中の起動の部品だけを共有する。

`spawner.ts` から引き継ぐ決まり:

- 子の環境から、Revisor の鍵、本人印、呼び出し元のトークンなどの秘密を抜く。
- 個人契約の印、git hook の準備、sandbox の値、Lictor の実行ファイルの解決 (開発版と本番版) を引き継ぐ。
- `Nexus::one_shot` は子の環境から `LICTOR_*` を抜くので、Lictor の起動には使えない。起動の口を別に作る。
- Windows では `wt.exe` 経由で開くため、手元に残る番号は `wt.exe` のもの。セッションとの対応は番号ではなく、`spawn_id` を渡して登録のときに突き合わせる。

### 4. Lictor の登録先

今の Lictor は `CONCORDIA_HOST` / `CONCORDIA_PORT` の 1 つの相手に全部を送っている。登録先だけを変えると、テスト宣言とローカル PR まで Nexus に届いてしまう。相手を 2 つに分ける。

| 相手 | 送るもの | 設定 |
|---|---|---|
| Nexus (新しい) | 登録・状態・出来事・許可の問い合わせ・WebSocket (`/v1/sessions*`、`/v1/stat/*`、`/ws`)、委託の控え | `NEXUS_HOST` / `NEXUS_PORT` (案) |
| Concordia (今まで通り) | テスト宣言、ローカル PR の提出、委託 | `CONCORDIA_HOST` / `CONCORDIA_PORT` |

- `NEXUS_*` が無いときは今と同じ動きにする。TS 版の Concordia が動いている間は 1 セッションずつ切り替えられ、戻すのも設定だけで済む。C++ 版へ入れ替えたあとは、`NEXUS_*` の無いセッションは登録先を失う。
- Nexus の側には WebSocket を受けるサーバが要る。Lapilli の HTTP サーバは 12-22 (33c28e7) に WebSocket を受けられるようになった。Nexus が固定している版 (f4aa7d5) には無いので、固定を上げる。新しい Lapilli は C++23 で、C++20 の Nexus も上げることになる。
- Nexus は、今 Lictor が使っている要求と応答の形をそのまま受ける。
- Concordia が要る情報は、Nexus が `/v1/nexus/observations` と `/cards` で送る。この受け口は C++ 版にだけある。TS 版が動いている間、Nexus に登録したセッションは Concordia の画面にも Discord にも出ない。
- 許可の問い合わせは Nexus が受け、カードは Concordia に作る。答えは Concordia のカードか、そのセッションの端末で返す。Nexus に承認の画面は作らない。今の C++ 版でカードに答えられるのは Cernere で名乗った持ち主本人だけで、loopback からは答えられない。本社 PC で答えるときも公開ホストの画面から開く。Nexus が答えを取りに行くまでの遅れもある。
- 審査の結果は、Revisor から Concordia の `/v1/revisor/notices` に届いたものを、回答と同じように Nexus が取りに行く (案。`GET /v1/nexus/notices` と受け取りの印を足す)。Concordia から Nexus へは今までどおり送らない。

### 5. 委託と起動の提案 (Concordia の台帳)

**委託の流れ**

```
子を頼むセッション → Lictor /v1/delegation/invoke
  1. Lictor → Nexus      控えを残す   { request_id, 内容のハッシュ }  → { site_id }
  2. Lictor → Concordia  POST /v1/federation/tasks { kind: "delegation", request_id, site_id, project, call_name, args }
  3. Concordia           DB に保存し、その拠点の Nexus にだけ貸し出す
  4. Nexus               控えと照合し、親の券を引き継いで起動する → { task_id, run_id, "launched" }
  5. 子が終わる          Nexus → 親の Lictor へ直接知らせる。Nexus → Concordia へ結果を送る
```

- **控えが要る理由:** `POST /v1/federation/tasks` は同じ PC のどのプロセスからも書ける。親のセッション ID を名乗るだけで起動できると、持ち主の個人契約が他のプロセスから動く。控えは、Nexus に登録したセッションが自分の秘密を添えて残す。Nexus は、控えの無い貸出、内容の違う貸出、親に券の無い貸出を断る。
- **親の券:** 番号も中身も Concordia と台帳には載せない (CC-UL-INV-05・19)。親と子の対応は Nexus の記録だけで決まる。
- **ひな形:** 台帳に載せるのは名前と引数で、文面の組み立ては Nexus が行う (判断4)。
- **応答:** `task_id` と状態を返す。短い待ちの間に起動すれば `run_id` も返す。同じ `request_id` の再送には同じ行を返す。

**起動の提案の流れ**

1. 提案 (`launch_proposals`) とカードは Concordia が作り、保存する。
2. 持ち主がカードで工程・司令塔を選んで「実行」を押す。Concordia は選んだ内容と押した人を保存し、台帳に入れる。
3. Nexus が貸出を受け、承認の記録を確かめてから券 (`card-approval`) を作り、起動する。
4. 台帳の状態を提案に写し、カードを閉じる。閉じるのは Concordia。

3 で Nexus が確かめること (照合の中身は案):

- 貸出が、同じ PC の Concordia から loopback で届いた。
- 承認した人の Cernere の利用者 ID が、Nexus に設定した持ち主と同じ。Cernere の無いソロモードでは、管理トークンで押した記録を持ち主の承認とみなす。
- 選んだ内容 (提案の版・工程・司令塔・プロジェクト) のハッシュが、承認の記録と同じ。
- その承認をまだ使っていない。

1 つでも合わなければ起動せず、`launch_failed` と理由を返す。押した人が本人かは、Concordia が Cernere で確かめる (Cernere の無いソロモードは上のとおり)。Discord の操作のように、Cernere で名乗っていない答えは承認に数えない。Nexus は Cernere に問い合わせない (判断7)。

CC-UL-INV-19 は「券は、仕事を動かすマシンの Concordia が、そこで確かめた本人の証拠から作る」で、同じ PC ならこの形で満たせる。別の PC へは CC-UL-INV-20 のとおり提案までしか渡さない。

**今の台帳に足すもの**

| 足すもの | 今 (C++ 版 P7h のコード) | 足さないと起きること |
|---|---|---|
| 行の保存 (SQLite) | プロセスのメモリだけ | Concordia の再起動で受けた委託が消える。さらに、Nexus の延長の問い合わせに「知らない貸出」と答え、ランナーは動いている作業を止める |
| `request_id` | 無い。送るたびに新しい行ができる | 再送で子が 2 つ起きる |
| 配り先の指定 (`site_id`) | 条件に合う中で一番空いているランナーに配る | 別の人や別の PC の Nexus に委託が行く |
| 種類 (`delegation`・`launch`) と項目 | 項目は `project`・`provider`・`brief` など 6 つで固定。知らない項目は断る | ひな形・工程・司令塔を渡せない |
| 本文の上限 | `brief` は 8,000 文字まで。提案の本文は 32,000 文字まで | 長い実装カードが台帳に入らない |
| 起動までの貸出 | 貸出は 5 分で、作業が終わるまで延長する。切れると、合わせて 3 回まで配る | 接続が 5 分切れると子が二重に起きる。親が空きを 1 つ使ったまま子を待つと、空きが 1 のとき進まなくなる |
| 断られたときの扱い | 別のランナーを待って列に残る | 配り先が 1 つなので、断られた委託がいつまでも待つ |
| 承認の記録 (押した人・確かめ方・選んだ内容のハッシュ) | 無い。提案の表 (`launch_proposals`) も C++ 版に無い | どの承認で何を起動するのかを Nexus が照合できない |
| 連合からの切り離し | 台帳は連合の口と一緒に作られる (`federation/runtime.cpp`) | ソロモードで台帳を立てられない |

- 委託と起動の提案の貸出は、起動した時点で終える。状態は `queued` → `leased` → `launched` / `launch_failed`、そのあと結果を受けて `done` / `failed`。`launched` の行は期限切れで配り直さない。
- 委託と起動の提案は、精査 (`review`) の段を通さない。Gen5 などの仕事は今までどおり通す。
- Nexus は `task_id` ごとに 1 回だけ起動する。同じ `task_id` が別の貸出で届いたら、起動せずに最初の `run_id` を返す。
- 断られたら `launch_failed` と理由を残し、親にも返す。

**どちらの記録を正とするか**

| 事実 | 正 | もう一方が持つもの |
|---|---|---|
| 受け付け、順番、配り先、提案の承認、カード | Concordia | Nexus は `task_id` と `proposal_id` |
| 控え、券、親と子の対応、使ったひな形 | Nexus | Concordia は持たない |
| 起動したか、動いているか、終わり方、使用量 | Nexus の走行 (`run_id`) | Concordia は `run_id` と結果の写し |

つなぎ直したときに `task_id` と `run_id` で突き合わせる。

| 食い違い | 扱い |
|---|---|
| Concordia は待ち・貸出中、Nexus には走行がある | Nexus の走行に合わせて `launched` にする |
| Concordia は `launched`、Nexus に走行が無い | 不明と表示し、配り直さない。やり直すかは持ち主が決める |
| Nexus に走行があり、Concordia に行が無い | 走行は止めない。結果は断られ、観測だけが出る |

**Concordia が止まっているとき**

- 新しい委託と実装カードの実行はできない。Lictor は `concordia_unavailable` を返す。Nexus へ直接頼む抜け道は作らない。
- 動いている親と子はそのまま続く。子の完了は Nexus から親へ届く。結果と観測は Nexus が保存し、戻ったら送る。
- 急ぐときの起動は、端末で `lictor` を開くか、dots から Nexus へ頼む。

**モード**

- **組織モード:** 台帳は立つ。ただし運用モードの M9 と CC-MODE-INV-07 は「組織モードの Cc は持ち主の個人の作業を扱わない」としている。判断5 で、持ち主のセッションからの委託が組織モードの Concordia を通る。「起動せず、個人契約も使わない。受け付けて配るだけ」と読み替え、文面を直す。委託の行は持ち主と管理者にだけ見せ、引数と本文は起動が済んだら消す (案)。
- **ソロモード:** 連合とは別に台帳を立てる (判断6)。中身は次のとおり (案)。

| 項目 | ソロモードの台帳 |
|---|---|
| 受け口 | 連合とは別の設定 (`CONCORDIA_NEXUS_LISTEN` など。`CONCORDIA_FEDERATION_` で始めない)。待ち受けは loopback だけで、外す設定は置かない。`/v1/nexus/*` も一緒に立てる |
| つなぐ Nexus | 同じ PC の持ち主の Nexus 1 つだけ。2 つ目の登録と、組織の専用ランナーの申告は断る。別の PC の Nexus はつながない (その PC の Concordia が受け持つ) |
| 名乗り | 組織モードと同じ拠点のトークン。同じ PC の他のプロセスと区別するために残す |
| 持ち主 | `CONCORDIA_OWNER_CR_USER_ID` の 1 人。拠点と利用者の対応表は要らない |
| 受ける仕事 | 委託、起動の提案、Gen5 の実装。未信頼の印の付いた依頼は断る |
| Cernere が無いとき | サービス中継の決定と同じく loopback を前提にする。カードへの答えと「実行」は、今の TypeScript 版と同じ管理トークンで受ける。loopback だけでは受けない (同じ PC の AI セッションも loopback を叩けるため) |

ソロモードの Concordia は連合の機能を持たないまま。運用モードの計画 1.3 に「台帳は持ち主の Nexus とのつなぎで、連合には数えない」と足す。

### 6. カードの管理

Concordia がカードを作り、保存し、閉じる。Nexus が持つのは、走行が人を待っているという事実だけ。

| カード | 作る | 閉じる |
|---|---|---|
| 実装カード (`owner-task`・`kaizen-proposal`・`agent-proposal`) | Concordia。提案も Concordia にある | 提案が `pending` を抜けたとき、Concordia が閉じる (今と同じ) |
| 許可の問い合わせ・質問・人の判断 (`nexus-judgment:<拠点>`) | Nexus の知らせを受けて Concordia が作る | 持ち主が答えたら Concordia が閉じ、答えを Nexus が取りに行く。端末で答えたとき、走行が終わったときは、Nexus の取り下げを受けて Concordia が閉じる |
| 管制から配られた仕事 (Gen5 など) の承認待ち | Concordia | 同上 |

今の文面とは次の所が食い違うので、直す。

| 文書 | 今の文面 | 直すこと |
|---|---|---|
| `2026-12-14-nexus-split.md` 第 6 章 | カードの「解決の正本は Nexus の走行」 | カードの正本は Concordia。走行が答えを受け取って再開したかの正本は Nexus |
| `2026-12-14-nexus-split.md` 第 1 章と NX-INV-04 | 「Cc → Nexus へ AI を動かす指令は出さない」「Cc からは始められない」 | 例外を 1 つ足す。同じ PC の Concordia が本人と確かめた、実装カードの承認 (判断7) |
| `spec/feature/nexus-cc-intake.md` 第 3・4 章と `nexus/intake` のコード | 「カードは Cc からは閉じない」。Nexus の次の報告で閉じる | 答えた時点で Concordia が閉じる。答えたあとの Nexus の報告で開き直さない |
| `tasks/2026-12-19-nexus-missing-parts.md` 段 N6 | 承認の口を Nexus に作る。案は「実行は Nexus の画面で押す」。受け入れ条件は「Concordia から届いた提案だけでは、何も起動しない」 | 押す場所は Concordia のカード。N6 に残るのは、答えの受け取り、承認の記録の照合、起動。受け入れ条件は「承認の記録の無い提案では起動しない」にする |
| `2026-12-09-hq-review-and-distribution-only.md` §8.3 | 承認は Nexus 自身の UI と MCP で受け取れる | 承認は Concordia のカード。管制なしで動く Nexus では、カードの要る仕事を受けない |
| C++ 版の計画 第 6 章 | 起動の提案は判断待ち | 移す。催促から外す決まり (決定 50) はそのまま使う |
| `config/mode.cpp` | ソロモードは `CONCORDIA_OWNER_CR_USER_ID` が無いと起動しない | 「ソロで Cernere が無いときは loopback 前提」の決定と合わない。Cernere の設定が無いときは求めない |
| `spec/design/service-relay.md` 4.2 | Cc が人の委譲トークンの署名・期限・`aud` を確かめてから運ぶ | Cernere の今の委譲は中身の読めない 30 秒・1 回限りの値で、使わずに確かめられない。確かめるのは受け側だけにするか、形を変える |

**判断カードの今の実装**

「判断カードは Concordia と台帳で受ける」を、TypeScript 版 (main) と C++ 版 (GitHub の P7h) のコードで確かめた。Concordia が受けて本人を確かめる所までは C++ 版にある。台帳にはつながっていない。

| 見たこと | TypeScript 版 | C++ 版 |
|---|---|---|
| カードの作成と保存 | ある (`control_cards`) | ある (`control_cards`。Hub・Nexus・依頼窓口・棚卸しなど) |
| 答えの受け取り | カードに答える口は無い。出所の画面で答える (`src/api/control-cards.ts:65`)。実装カードは `/v1/launch-proposals/:id/run` | ある。`POST /v1/control/cards/:id/answer`。受けるのは Nexus から来たカードと棚卸しのカードだけで、他は 409 (`http/nexus_routes.cpp:214`) |
| 本人の確認 | 管理トークンだけ。押した人は固定で `owner` と残る (`src/api/launch-proposals.ts:107`) | Cernere で名乗った利用者が、カードの持ち主と同じときだけ (`http/nexus_routes.cpp:217`)。棚卸しのカードは管理者 |
| 答えの保存 | 実装カードは、承認と券を同じ取引で保存する (`src/launch-proposals/service.ts:268`) | 表 `nexus_card_answers` に保存する (`nexus/answers.cpp:12`)。台帳には残さない |
| 台帳とのつながり | 台帳が main に無い | 無い。台帳が「人の判断待ち」になっても判断カードはできない。Gen5 は断られた扱い (`federation/ledger_distributor.cpp:22`)、依頼窓口は再投入を頼む作業カードになる (`desk/policy.cpp:366`) |
| Nexus が答えを受け取る | Nexus に実装が無い | 取りに行く口はある。Nexus の側の送り手・受け手は main に無い |
| 答える画面 | 実装カードはある | 無い。API だけ (`spec/feature/nexus-cc-intake.md` 第 5 章) |
| 実装カード | ある | 提案の口が無い |

ここから決まること:

- **動いているセッションの判断カード:** 今の形で足りる。セッションはすでに券で立っていて、答えは新しい起動ではない。Nexus は、答えた人が自分の持ち主かだけを見て続ける。
- **実装カード:** 新しい起動なので、上の承認の記録を台帳に足す。Concordia の本人確認は C++ 版の答えの口と同じ決まり (管理者でも持ち主でなければ断る) を使う。Nexus はその確認を信じ、承認の記録を照合して起動する (判断7)。
- **台帳につなぐ所:** 台帳の `needs-human` を判断カードにし、答えたら仕事を列に戻す。答えと答えた人を台帳の行にも残す。
- **カードに答える画面:** C++ 版に作る。無いと、実装カードも判断カードも画面から押せない。

## 移行の順番

段の名前は L を付ける。N は [Nexus の作業指示](tasks/2026-12-19-nexus-missing-parts.md) の段。

| 段 | すること | Nexus の段 | 前提 |
|---|---|---|---|
| L0 | C++ 版 Lictor の遅れを埋め、切り替えの日を決める | なし | なし |
| L1 | サービスの操作を Lictor の中で行う | なし | L0 |
| L2 | worktree を Lictor `/v1/worktree` に揃える。Structor に `worktree prepare` を足す | なし | L0 |
| L3 | Nexus の土台と券。Lapilli の固定を上げ、個人契約を既定にする | N1・D1・N2 | なし (L1・L2 と並行できる) |
| L4 | Nexus から Lictor を起動・停止する。登録先を分ける | N3 | L3 |
| L5 | 呼ぶ側を移す。入力・許可・回答・審査の結果を Nexus で受ける | N4・N6 | L4、C++ 版の `/v1/monitor` (P8 の残り)、Revisor の送り手 |
| L6 | (a) 委託、(b) 実装カードの起動、(c) 個人契約の単発の推論を移す | N3 の上に足す。(b) は N6。Codex は N7 | L4、C++ 版の台帳への追加。(b) は `launch_proposals` の移植、カードに答える画面、承認の記録 (判断7)。ソロモードは台帳の連合からの切り離し |
| L7 | Concordia から実行コードを外す | X4、C++ 版の P10 | L1〜L6、C++ 版の P8、入れ替えの指示 |

- N5 (外から届く道) はこの移行の前提ではない。
- L4 から L6 は、一部のセッションでの試しに留める。日常の起動を Nexus に切り替えるのは L7 と同じ時にする。観測とカードの受け口が C++ 版にしか無いため。
- L6 の中の順は、台帳を連合から切り離す、台帳に足す、(a) をソロモード・組織モードの順に試す、(b) を同じ順に試す、とする (案)。つなぐ相手が 1 つのソロモードのほうが確かめやすい。
- (b) は、Cernere への `concordia` と `nexus` の登録を待たない (判断7)。(a) より後にするのは、`launch_proposals` とカードに答える画面を先に作るため。
- L7 までに L6 の (b) が済まないと、入れ替えのあと、実装カードは積めても起動できない。入れ替えの指示の前に確かめる。

### 二重に作らないための線引き

- 起動・一覧・入力・停止は N3 と N4 の成果物をそのまま使う。Lictor にも Concordia にも作らない。
- worktree の中身は Structor の 1 か所。Lictor と Nexus は呼び出しの薄い層だけを持つ。
- 単発の推論は `Nexus::one_shot` を使う。Lictor の sidecar には足さない。12-10 の 1 段目から外す点。
- TS 版で手を入れるのは、必要になった場合の `ProposalLaunchPort` (`src/launch-proposals/launch-port.ts`) の差し替えだけ。C++ 版の入れ替えが L5 より大きく遅れるときに限る。
- C++ 版に足すのは、審査の結果を取りに行く口、`/v1/monitor` の中身、台帳への追加、`launch_proposals`、カードを閉じる決まり、カードに答える画面。`/v1/monitor` は P8 の残り、台帳と提案は P9 に入れてもらう (案)。
- 委託の受け口は Concordia の台帳だけにする。Nexus に委託を直接受ける口は作らない。

### L0 の中身: C++ 版 Lictor の遅れ

`cpp/` の移植は 12-15 に完了と記録されているが、読んだ範囲では次が `cpp/` に無い。

- 12-20 に TS 版へ入ったセッションごとの秘密と本人印
- sidecar の `/v1/delegation/invoke`、`/v1/cloud-work/runs`、`/v1/taskflow/tasks`

本社 PC の hook は、12-22 の作業記録では TS 版 (`Lictor/bin/lictor.mjs`) を指している。L1 と L4 の実装先は C++ 版とし、L1 だけは TS 版にも同じ変更を入れる (案)。切り替えの日を待たずに使えるようにするため。

### 受け入れ条件

**L1**

- 競合があると Excubitor を呼ばず、自分の宣言も残らない。
- Excubitor が失敗・時間切れでも宣言が外れる。
- Concordia が止まった状態で `start` は通り、`stop` と `restart` は断られる。
- Concordia 自身の再起動が最後まで進み、宣言の状態が応答に出る。
- `lictor cli` の使い方が変わらない。競合したときは相手が応答に出る。
- TS 版と C++ 版の Concordia のどちらを相手にしても通る。C++ 版で宣言の口が切られているときは断る。

**L2**

- 新しい worktree に設定が写り、起動時の信頼確認が出ない。既存のファイルは変わらない。
- Structor が断ったとき、素の `git worktree` に切り替えない。
- 応答が失われたあとの再送で、worktree もブランチも増えない。

**L3** (N1・N2 の受け入れ条件に加えて)

- Nexus が新しい Lapilli でビルドでき、今のテストが通る。
- 契約の指定が無い起動は、子の環境に API キーが無い状態で動く。

**L4** (N3 の受け入れ条件に加えて)

- `NEXUS_*` を渡したセッションは Nexus にだけ登録され、テスト宣言とローカル PR は Concordia に届く。
- `NEXUS_*` を渡さないセッションは今と同じに動く。C++ 版の Concordia が相手のときは、登録に失敗しても CLI が使える。
- Nexus の観測が C++ 版の `/v1/nexus/observations` に受け取られる (200 件・64 KB まで)。
- 停止は Lictor の `/v1/shutdown` を先に試し、時間内に終わらないときだけ強制停止する。自分の `spawn_id` でないものは止めない。
- 子の環境に、管制の鍵、本人印、呼び出し元のトークンが残らない。

**L5**

- 許可の問い合わせと質問に、端末を開かずに答えられる。答えるのは、そのセッションの端末か Concordia のカード。
- カードに答えると Concordia がその場で閉じ、Nexus の次の報告でも開き直さない。端末で答えたときもカードが閉じる。
- Revisor の審査の結果が、Nexus に登録したセッションに届く。

**L6**

- 券のあるセッションからの委託は台帳を通って動く。控えの無い委託、内容が控えと違う委託、親に券の無い委託は Nexus が断り、理由が親に返る。
- 券の番号が、Concordia の DB・応答・貸出のどこにも出ない。
- 同じ `request_id` を 2 回送っても、貸出の応答が失われて配り直されても、子は 1 つしか起きない。
- 委託は指定した拠点の Nexus にだけ届く。
- 空きが 1 の Nexus で、親が子を待っても止まらない。
- 子が動いている間に Concordia を再起動しても、子は止まらず、結果があとで台帳に入る。
- Concordia が止まっている間、委託は `concordia_unavailable` で断られ、動いている子の完了は親に届く。
- 実装カードの「実行」は、承認した人・内容のハッシュ・未使用の 3 つが合うときだけ起動する。loopback 以外から届いた承認と、承認の記録の無い提案では起動しない。
- Nexus の側で実装カードからの起動を止めると、Concordia で「実行」を押しても起動せず、理由がカードに出る。
- 持ち主でない管理者が「実行」を押しても断られる。
- 判断カードに答えると、答えと答えた人が台帳に残り、待っていた仕事が続く。
- ソロモードで、委託と実装カードが台帳を通って動く。loopback 以外からの接続、2 つ目の Nexus、未信頼の印の付いた依頼は断られる。
- ソロモードで `CONCORDIA_FEDERATION_*` を設定すると、今までどおり起動しない。
- 今の委託のひな形ごとに、Concordia と Nexus で同じ起動引数と環境になる。
- 個人契約の単発は、子の環境に API キーが無い状態で動く。Concordia に個人契約の単発を起動する経路が残らない。

**L7**

- Concordia の起動コードを呼ぶ所が、リポジトリの中にも外 (Castra の hook・skill、`lictor cli`、dots) にも残っていない。
- 今 `/v1/sessions` に送っている hook (`concordia-hook.mjs` の 8 つの出来事) の行き先が決まっている。
- 入れ替えのあと、戻す手順を 1 回試してある。

## 範囲に入れないもの

- hook による操作の制限 (harness) の見直し。中身を見直して Nexus に持たせる方針が、12-22 に別のセッションで出ている。
- Concordia の PR・リリース・デプロイ・GitHub の git 操作、クラウドの作業。
- Discord のセッションごとのスレッド表示。
- スタンピード、残量の読み取り、組織の専用ランナー。
- 個人契約の関所の作り直し (次の節)。
- Nexus とのつなぎをサービス中継 (`spec/design/service-relay.md`) へ載せ替えること。中継の移行の表に Nexus は無い。

## 12-10 のもう 1 つの問い (関所の出し直し)

12-10 の問いは「持ち主の作業の続きは通し、他人のきっかけは止める形で出し直してよいか」だった。12-21 の仕様の書き直しで決まったのは半分だけ。

- **決まった:** Lictor に接続したセッションへの入力には関所を掛けない (12-10 の持ち主の判断として仕様に残った)。持ち主の作業の続きは通る。
- **残っている:** 同じ理由で、他人がきっかけの入力も、Lictor のセッションには関所を通らずに届く。起動の側では他人のきっかけは今も止まる。

この文書の移行はこの答えを待たない。L5 で入力を Nexus が受けるようになると、「渡せるのは本人の指示で立てたセッションだけ」(N4) が働く。入力の送り主で分ける決まりは N4 に無いので、必要ならそこに足す。

## 確かめていないこと

- C++ 版 Concordia の手元の枝 `feat/cpp-p7i-p8` のコード。計画の文面と作業の報告は記録で読んだが、コードは GitHub に無く読めていない。枝を GitHub に出すか、`git diff 49b432d9..feat/cpp-p7i-p8` の結果をもらえれば確かめられる。
- 台帳とカードのコードは P7h の版で読んだ。手元の枝で変わっているかは分からない。作業の記録では P9 は未着手。
- タスク台帳の保存先。C++ 版の計画に合わせて SQLite とした。サービス中継の設計で決まった Horreum 経由の保存 (D18) は、運営エンジンの個体とキックの台帳についての決定で、タスク台帳にも当てはまるかは書かれていない。
- 本社 PC の C++ 版をどちらのモードで動かす予定か。
- Concordia が起動するセッションの Lictor が TS 版か C++ 版か。hook の設定だけを確かめた。
- 12-22 の「C++ 版への入れ替えで困る呼び出し元」の文書。本社 PC にだけあり、作成したセッションの記録から読んだ。移し先の考え方はこの文書と揃えてある。
- Excubitor の側のコード。操作の口は Concordia の呼び出し方から読んだ。
- Windows での Lictor の子プロセスの止まり方。
- 常駐の子プロセスを扱う部品を Lapilli に足すか Nexus に持つか。N1 の着手の前に持ち主が決める項目で、この文書では選ばない。
