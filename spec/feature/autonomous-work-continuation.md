---
type: feature
title: "自走継続 — 朝タスク仕分け + 停止セッション nudge"
description: "朝タスクを確認系/実装系に仕分けして自動処理する morning-tasks delegation テンプレと、Lictor が送る transcript frame の最終時刻を基準に応答が止まったセッションへ続行を促す stalled-session-nudge watcher の 2 機構を定義する。質問待ち除外・cooldown・fire-and-forget inject など運用上の安全策も規定。"
service: concordia
domain:
  - autonomous-continuation
  - session-coordination
tags:
  - typescript
  - lifecycle
  - delegation
  - state-machine
  - injection
  - polling
  - resume
  - monitoring
status: implemented
updated: 2026-10-24
---


# 自走継続 — 朝タスク仕分け + 停止セッション nudge

委託または明示ゴールのある実装の活動中にも、同じ10分tickで根拠付き概算%の報告を要求する。
対象・重複抑止・停止上限・報告要求と配達の区別は [定期進捗報告](periodic-progress-report.md) を正本とする。

ユーザ指示 (2026-06-23) に基づく 2 つの自走支援機構。 共通の原則:

> **確認系 (人間がやる) タスクは整理して提示するだけ。 実装系 (AI がやれる) タスクは
> 残作業がなくなるまで実装する。 人間の判断が必要になったら ask で止める。**

「止まっている」 の定義 = **Lictor から会話の frame が設定された idle 閾値以上届いていない** こと。

---

## 1. 朝タスクの仕分け処理 (`morning-tasks` delegation テンプレ)

`src/delegation/seed.ts` の `morning-tasks` テンプレ。 `MorningScheduler` が毎朝 8 時に
今日期限の Memoria タスクを取得して invoke する (起動経路は従来通り)。

旧仕様: 「AI 実行可能なものを最大 3 件だけ自動処理、 人間タスクはスキップ」。

新仕様:
- 全タスクを **確認系 (人間がやる)** / **実装系 (AI がやれる)** に仕分ける。
  迷うものは確認系 (人間側) に寄せる。
- **確認系** (実機確認 / ブラウザ操作 / 外部サービス設定 / データ手入力 / 物理操作 /
  対人 / 本人判断) → **実行しない**。 「今日 人間がやること」 として整理して提示。
- **実装系** (コード修正 / CLI / PR / 設定変更 / ステータス更新 / 調査) →
  **残作業がなくなるまで実装** (件数上限なし)。
- 人間の判断が要る点が出たら決め打ちせず **ask で質問して保留** (進行を止める)。
- 最後にサマリ (① 人間がやること / ② AI が実装したもの / ③ 判断待ちで止めたもの) を
  投稿して `/session-end`。

---

## 2. 停止セッションの続行 nudge (`src/control/stalled-session-nudge.ts`)

全 active セッションを周期走査し、 **設定された idle 閾値以上応答が無い** ものに「残作業を確認して続行 /
判断が要るなら ask で停止」 を `session.inject` で流し込む watcher。

### idle 判定は Lictor の最終 frame 時刻 (全 provider 共通)
`last_seen_at` は WS ハートビート由来で「プロセス生存」 signal にすぎず idle を表さない。
**Lictor が transcript を tail して Concordia へ送った transcript frame の最終時刻**
(`transcript_logs` の `MAX(ts)`、 `TranscriptLogsRepo.tsSpan().last_ts`) を、 Claude Code /
Codex CLI を問わない共通の「最後に会話が動いた時刻」 として使う (2026-10-24 neco 指示)。
委託 run の watchdog (`src/delegation/run-watchdog.ts`) と同じ情報源である。

provider ごとの transcript ファイル mtime・サイズは書き込み方が provider で異なり進捗を
正しく表さないため、 Concordia 側で見に行かない。 mtime は Lictor の frame が 1 件も
届いていないセッションに限る後方互換としてだけ使う。 idle 判定・「前回確認後に動いたか」
の判定・配達記録 (`claimNudgeDelivery`) の比較はすべてこの共通時刻で行う。

### ask 待ちは除外
意図的に人間判断を仰いで止まっているセッションは nudge 対象から外す — 「続行しろ」 と
被せると人間の判断停止を踏み潰すため。待ち判定には次の 2 signal を使う。

- 最後の assistant メッセージにある ```ask フェンス。ask の後に user 回答が来ていれば
  「回答済み」とみなす。判定は `isAwaitingHumanInput()` (純関数、transcript 末尾 64KB
  のみ読む)。
- `discord_pending_questions` に残る未回答の質問カード。AskUserQuestion 由来のカードは
  transcript に ask フェンスを残さないため、DB の未回答行を正本として先に確認する。

質問カード状態を照会できない場合は安全側でそのセッションを除外し、他セッションの走査は
続ける。

### cooldown
一度 nudge したら `cooldownSec` (既定 = idleSec) は再 nudge しない (per-session の
in-memory タイムスタンプで抑止)。 消えた session の記録は毎周掃除する。cooldown 経過後も、
前回 nudge 以降 Lictor の最終 frame 時刻が動いていなければ「前回確認に無反応」とみなし、再確認を
送らない。さらに [人間応答待ちの確認制御](human-response-confirmation.md) の永続状態により、
人間の反応がない間は assistant/tool が動いても再確認しない。

Cc 再起動で in-memory 記録が失われた場合も、Claude Code / Codex CLI 双方の transcript
末尾が `[自動確認]` で始まる user メッセージのままなら、未応答の nudge と判定して再送を
抑止する。後続の assistant 応答や tool activity は transcript 側の未応答判定を解除しても、
人間応答の永続 gate を解除しない。

### 3 アウト (`src/control/auto-confirm-strikes.ts`)
自動確認はセッションが返答するたびに再開できるため、通知待ちのセッションと「確認 → 返答 → 確認」を
繰り返してしまう (2026-10-05 neco 指示「確認処理がループする。人間の反応が無ければ待機すること」)。
人間の反応が無いまま連続 3 回自動確認を送ったら、以後はセッションが返答していても送らない。
2026-11-04 neco 指示により状態分類による例外は廃止。未完了は実行可能な作業の存在を証明しない。

2026-11-16 neco 指示「Goal & Go を基本とし、残作業が無くなるまでループ。自動確認そのものは止めずに進捗を記録する」により、
3 アウトで止めるのは Cc が作業状態を確認できないときに限る。
同日の neco 指示「不明でも確認してくれ」により、`state=unknown` も止めない側へ移した
(根拠: 管制ボードで 23 件中 unknown 7 件、自動確認の記録なし 16 件)。

- 止める: 状態照会 (`resolveWorkState`) を持たない構成、委託の定期進捗 (scope)。
  どちらも上限後は作業状態の外部照会もしない。
- 止めない: 状態照会を持つ構成のすべての `state` (task-active / task-blocked / delegation-wait / review-needed /
  review-wait / review-failed / merge-confirmation / reflection-needed / unknown)。状態照会が失敗した回 (unknown 扱い) も含む。
  上限後も作業状態を照会して確認を送り、停止予告は添えない。
- 往復の抑止は 3 アウト以外の仕組みが受け持つ: 前回確認に無反応なら送らない (cooldown)、作業状態が変わらない回は
  Discord へ報告せず AI の `[変化なし]` 返信も流さない (下記「変化なしは報告しない」)。
  同じ中身の unknown も毎回確認を送る (旧 `cc_followup_unknown_notice` による一度だけの抑止は廃止。変化の無い回は
  「変化なしは報告しない」と同じく inject だけ行い `session.stall_nudged` を出さない)。
- 人間待ち・質問カード・ask・人間応答待ちの永続 gate・部署の auto_check off は状態に関係なく従来どおり止める。

- 回数はセッション metadata `cc_auto_confirm_strikes` に置き、Cc 再起動をまたいで保持する。
- 3 回目の本文に、新しい入力・進展通知まで自動確認を送らない停止予告を添える (上限で止める回だけ)。
- 回数の記録は全状態で続ける。状態照会を持つ構成では、上限を超えても state の移り変わりで止まることはない。
- 回数を 0 に戻すのは来歴の確かな人間の入力 (`question.answered`、依頼者付きの `session.inject`) と既存 nudge-delivery が受け取る新しい審査・委託・taskflow完了通知。
  判定は [人間応答待ちの確認制御](human-response-confirmation.md) の `humanResponseSession` と共通。
  自動確認、AI返答、状態分類の変更、既記録以前の時刻の通知では戻さない。明示停止・人間判断待ち・未回答質問は解除しない。

### AI が進められる作業の継続誘導 (CC-HUMAN-TODO-02)
2026-10-08 neco 指示「AIが実装中のものは、引き続き状況と残作業確認して処理を進めるよう自動確認で誘導」。

- 作業状態 (`selectSessionFollowupState`) が `task-active` / `review-needed` / `review-failed` /
  `merge-confirmation` / `reflection-needed` のとき、
  本文の末尾に「状況と残作業を確認し、許可済みの範囲で処理を進める。人間の判断・回答が要る点は
  human-wait か ask で待機する」を添える。この送信も 3 アウトの回数に数える (止めるかは上記 3 アウトの規則)。
  同じ結果の確認・報告は進捗ではない。実行可能な項目が無ければ一度理由を報告して待機する。
- 全 state の本文に「人間の判断が要らない残作業は確認を求めずに進める」を添える (2026-11-16)。
- `review-failed` の本文は「人間の判断を待たずに所見と失敗記録を読んで修正し、同じ PR へ再提出する。通るまで繰り返す。
  同じ方式で 3 回直らなければ方式を見直す (three-out-rule)。結果不明の提出は再送せず状態を確かめる」を添える (2026-11-16)。
- `review-wait` / `delegation-wait` / `task-blocked` / `unknown` には継続誘導を添えない (待機中へ「処理を進めて」と促さないため)。

### 変化なしは報告しない (`src/control/followup-progress.ts`)
2026-11-16 neco 指示「前回と作業状態が変わらない場合は確認 (inject) はするが Discord へは報告しない」。

- 2026-11-16 neco 指示「自動確認の更新判定も (管制と) 同じようにやって」: 指紋は追跡状態 (state・Actio タスク。
  ほぼ unknown で空) ではなく、**観測された実際の動き**から作る (`src/control/session-activity.ts`)。
  - 会話: 末尾の最後の自動確認 (`[自動確認]` で始まる user 発言) 以降の人間の入力。自動確認への返答
    (`[変化なし]` や tool_result だけの読み直し) は動きに数えない。末尾 64KB に自動確認が見えないほど
    会話が進んでいれば最終活動時刻 (transcript frame) で比べる。
  - git: HEAD と作業ツリー (`status --porcelain`) の内容 (`src/control/session-activity-observe.ts`)。
  - PR の status/checkStatus と委託の status。
  - サイドチャンネル現況 (`/v1/stat`) の最終報告時刻。
  - 観測できなかった項目は null として指紋に入る。
- 自動確認を送るたび、この指紋をセッション metadata `cc_followup_progress`
  (`{fingerprint, unchanged_count, last_checked_at, last_changed_at, state}`) に記録する。`state` は表示用で指紋に入れない。
  比較 (`classifyActivity`) と停止判定 (`isActivityStalled`、2 回以上変化なし) は管制
  ([control-session](control-session.md) §4) と同じ純関数を使い、変化あり / なし・止まっているの基準を一致させる。
- Discord には自動確認を一切投稿しない (2026-11-19 neco 指示)。`session.stall_nudged` は WS 購読者向けに
  従来どおり発行するが、Discord 配信境界 (`src/discord/session-event-discord-policy.ts` の
  `isDiscordSilentEvent`、`src/discord/bot.ts` の `routeEvent` 冒頭) で落とし、「🔔 [自動確認]」は投稿しない。
  セッションへの自動確認 (inject) は変えない。復旧: この変更を revert すれば変化のあった回の投稿に戻る。
- 指紋が前回と同じ回は `session.stall_nudged` を出さない。見送りは
  info ログ (`stall nudge report skipped: no observed activity since previous check`) に残す。本文に
  「前回の自動確認から観測できる動きはありません。確認と実行可能な作業は続け、報告することが無ければ返信は
  `[変化なし]` の一行だけにする」を添える。変わった回・初回は従来どおり `session.stall_nudged` を発行する (Discord へは投稿しない)。
- assistant 発言の本文が trim 後ちょうど `[変化なし]` なら Discord / Slack へ流さない
  (`src/platform/session-message-relay.ts`)。それ以外の発言は従来どおり。
- 状態照会を持たない構成と委託の定期進捗は比べない (従来どおり)。
- 復旧: metadata `cc_followup_progress` を消せば次の自動確認は「変化あり」として `session.stall_nudged` が発行される (Discord へは投稿しない)。
- human-wait・未回答の質問カード・ask 待ち・人間応答待ちの永続 gate・「前回の確認に無反応」の
  抑止は、作業状態に関係なくそのまま効く。継続誘導は新しい実行許可ではない。

### 進捗率と原因調査モード (2026-11-18)

neco 指示「管制というからにはちゃんと管理させたい」「止まっているセッションをしばいたりする」
「自動更新で現状の進捗率を計算して変化がない場合は原因調査モードに入る。人間の指示待ちか作業完了のどちらかを判断し、
作業完了の場合は人間にセッション終了を提案する」。
実測 (2026-11-18 の管制ボード): active 13 件のうち state が取れた 7 件がすべて `unknown`。Actio タスクを紐付けていない
セッションは最後の分岐で必ず `unknown` になり、PR は現在の branch でしか照合しないため、マージ後に登録が main へ戻ると
マージ済み PR を見失う。lictor-74e880ef は PR #3884 のマージ・反映まで終えた後、`unknown` のまま同じ自動確認を約 30 回受けた。

- FU-RATE: 自動確認のたびに作業項目から進捗率 (0〜100 の整数) を決定的に計算する (`src/control/followup-progress-rate.ts`)。
  作業項目 = 紐付いた Actio タスク + このセッションが提出した PR。各項目の値は タスク open 0 / in_progress 30 /
  blocked 30 / done 100、PR は審査中 60 / 審査失敗・要対応 50 / Test OK 80 / merged 90 / closed は数えない。
  `unknown` のタスクは数えない。項目が無ければ null (未計測)。進捗率は表示と変化判定の入力で、完了の断定には使わない
  (merged 後の反映は Cc が観測できないため 100 にしない)。
- FU-PR: このセッションの PR は branch ではなくセッション id で引く (open は `sessionId` 一致、決着済みは
  `findLocalPrBySession`)。branch が変わっても提出した PR を見失わない。
- FU-UNTRACKED: タスク・PR・委託のどれも無いセッションは `unknown` ではなく `untracked` (作業項目なし) とする。
  本文で「人間の指示に対応する Actio タスクを紐付ける。終わっていれば原因調査に従う」を案内する。
  Actio を読めない・binding が古い場合は従来どおり `unknown`。
- FU-INVESTIGATE: 観測された動きの指紋に進捗率を加え、前回と同じ回は「原因調査モード」の本文を送る
  (`src/control/followup-investigation.ts`)。従来の「`[変化なし]` の一行だけ返す」案内は使わない。セッションは次のどれかに決める:
  1. 人間の指示待ち → ask マーカーで質問を出すか human-wait を記録して待機する。
  2. 作業完了 (依頼・反映・後片付けが済み) → ask マーカーで人間にセッション終了を提案する (選択肢: 終了する / 続ける)。
  3. 進められる作業が残っている → 止まっていた原因を 1 行書いてその作業を進める。
  1・2 の後は既存の ask / human-wait / 質問カードの抑止で自動確認が止まる (管制の追加指示も同じ条件で送らない)。
  セッションを Cc が勝手に終了させない (終了は人間の回答を受けたセッション自身が行う)。
- 「変化なしは Discord へ報告しない」は維持する (原因調査の本文も同じ回の扱い)。
- 復旧: metadata `cc_followup_progress` を消せば次回は変化ありに戻る。revert すれば従来の `[変化なし]` 案内に戻る。

### 人間のやることの報告 (CC-HUMAN-TODO-01)
2026-10-08 neco 指示「自動確認時に人間のやることが残ってればメンションつけて報告。ピン留めもする。
前回の自動確認から人間のやることに動きがなければ通知はしない (自動確認は止めない)」。

- 巡回は毎周、auto_check が off の部署と常駐セッションを除く全 active セッションについて、
  人間のやることを照合する。idle・cooldown・3 アウト・人間待ちによる AI への確認の抑止とは独立。
- 集約対象と正本 (新しい正本は作らない):

| 種別 | 正本 |
|---|---|
| 判断待ち | session metadata `cc_human_wait` (`POST /v1/sessions/:id/human-wait`) の summary と Actio 参照 |
| 未回答の質問 | `discord_pending_questions` の未回答・未クローズ行 |

- 項目の種別・本文・参照から要約値 (sha256) を作り、session metadata `cc_human_todo_report` に
  報告済みの値として残す。時刻は要約値に含めない。
  - 初回、または前回の値と違う → セッション thread へメンション付きで一覧を投稿し、ピン留めする。
    前回の報告のピンは外す (`discord_human_todo_pin`)。
  - 前回と同じ → 人間向けの通知は出さない。
  - 項目が無くなった → メンション無しで解消を 1 回知らせ、ピンを外し、記録を消す。
- 記録は配信前に同期で行い (巡回が重なっても二重投稿しない)、送信に失敗したら同じ値の記録だけを
  戻して次の巡回で再送する。
- メンション先は管理画面の通知先 (`resolveMentionUserId`)、未設定ならセッションの依頼者。
  本文には人や AI の書いた文が入るので、`allowedMentions` でその 1 人に絞る。
- 未回答の質問の項目には、その質問カードの Discord メッセージ URL (`<guild>/<channel>/<message>`、
  channel はカードの投稿先 → セッションのスレッド、guild はチャンネル行の scope で本社/子会社) を添える
  (2026-10-18 neco 指示、`src/control/human-todo-question-link.ts`)。message id・チャンネル・guild の
  どれかが引けない質問と、メッセージ位置を持たない配信先 (Slack 等) はリンク無しで今どおり出す。
  リンクは要約値に含めず、1 項目 300 字・本文全体 1900 字 (メンション込みで 1 通 2000 字) の内側に収め、
  収まらない項目は「ほか N 件」に回す。
- [承認インボックス](approval-inbox.md) の再訪通知は「人間が戻ったとき」に出す別の面で、
  こちらは自動確認の巡回で内容の変化を知らせる面。どちらも既存の正本を読むだけで、回答・解決は
  既存の経路で行う。

### nudge 本文
全 provider 共通の自然言語: ①未完があれば範囲を小さくして再実装 ②判断が要れば ask で
停止 ③これは終了指示ではなく、残作業が無い場合も自発的に `/session-end` せず、人間へ
終了可否を質問して待機する。

### 設定 (env)
- `CONCORDIA_STALL_NUDGE_ENABLED` (既定 `0` = OFF。`1` で ON。個人契約では ON でも注入は inject の関所で止まる。[個人契約での自動起動の停止](personal-contract-auto-stop.md))
- `CONCORDIA_STALL_NUDGE_INTERVAL_MS` (既定 `600000` = 10 分)
- `CONCORDIA_STALL_IDLE_SEC` (既定 `600` = 10 分)
- `CONCORDIA_STALL_NUDGE_COOLDOWN_SEC` (既定 `CONCORDIA_STALL_IDLE_SEC` と同じ)

idle 閾値は巡回間隔と同じ 10 分に揃える (2026-08-09 neco 指示)。 「ゴールへ進んでいない
セッションを 10 分ごとに確認する」が成立するのはこの組み合わせのときだけで、 従来の 1 時間では
止まったセッションを丸 1 時間放置してから初めて声をかけていた。cooldown も同じ 10 分だが、
無反応のセッションへ確認を積み重ねることはなく、人間の反応後に再停止した場合のみ最短 10 分間隔で
再確認する (2026-08-27 neco 指示)。

fire-and-forget: WS 未接続なら inject は silent drop。 status 変更は行わない。
