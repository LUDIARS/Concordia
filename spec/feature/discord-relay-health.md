---
type: feature
title: "Discord 配達の停止判定 — 止まったことに気づけて、原因の分類が残る"
description: "Concordia に保存した発言が Discord へ届かなくなったことを、保存済みの発言と配達記録の差から判定し、API・管理画面・報告チャンネルで知らせる。配達が止まる全箇所は理由の分類を残す。"
service: concordia
domain: discord-relay-health
tags:
  - discord
  - relay
  - observability
status: implemented
related:
  - discord-lictor-relay.md
  - discord-chat-relay.md
updated: 2026-12-02
---

# Discord 配達の停止判定

> 所属ドメイン: [`discord-relay-health`](../domains/discord-relay-health.domain.json)

neco 指示 (2026-12-02): 「停止を判断できるようにしたい」。

## 1. 起きたこと

2026-12-02、1 つのセッション (`lictor-0d421f88`) の会話は Concordia に保存されていたのに、Discord のスレッドへ
配達されなかった。assistant の発言 32 件のうち配達記録があるのは最初の 1 件だけで、止まった理由は
ログにも残らなかった。同じ webhook を使う他のセッションは届いていたため、全体の故障ではなく、
**止まっても誰にも分からず、調べても理由が見えない**ことが問題だった。

配達の入口 (`src/discord/egress.ts`、`src/discord/bot.ts` の購読) には、何も返さずに処理を終える分岐が
多数ある。そのうち失敗にあたるものは、ログも集計も残さなかった。

実機で確定した原因 (2026-12-02): webhook の表示名は作業名から作られ、Discord は `discord` を含む表示名を拒否する。
作業名に `Discord` を含み、表示名の指定が無いセッションは、作業名を登録する前の最初の 1 件を除いて、送信がすべて失敗していた。
作業名から語を外すと配達が戻った (06:18:55)。

## 2. 不変条件

| ID | 内容 |
|---|---|
| CC-RLYH-01 | 配達が止まる全箇所は、理由の分類 (下の表) を 1 つ持つ。失敗にあたる分類は、同じセッションと理由の組みにつきプロセス内で 5 分に 1 回だけ警告ログに残す。発言の本文はログにも集計にも入れない |
| CC-RLYH-02 | 停止の判定は、DB の保存済みの発言と配達記録の差だけで決める。プロセス内の集計に依存しないので、再起動しても判定は変わらない |
| CC-RLYH-03 | 配達を期待する発言は、Discord の面が有効な有効セッションの、最終回答 (`phase=final_answer`) で、中継してよいもの (`isRelayableCanonicalMessage`) とする。直近 6 時間より古い発言は数えない |
| CC-RLYH-04 | `stalled` は「期待する発言のうち最も古い未配達が猶予 (180 秒) を超え、かつそれより新しい配達記録が無い」ときだけ。猶予内の未配達は `pending`、後続が届いている場合は途中の取りこぼしとして `ok` に数える (停止ではない) |
| CC-RLYH-05 | 通知は停止になったセッションをまとめて 1 通、報告チャンネルへ出す。同じ停止 (停止のまま) では再通知しない。停止でなくなったら記録を消す。投稿に失敗したら次の周期で再試行し、同じ停止につき 3 回で止める。本文はセッションの短縮 ID・未配達の件数・経過時間・理由の分類だけで、発言の本文を含めない |
| CC-RLYH-06 | 判定・API・通知は読み取りと報告の投稿だけを行う。配達の再送・修復・セッションの停止はしない |
| CC-RLYH-08 | webhook の表示名は、Discord が拒否する語 (`discord`、`clyde`、大文字小文字を問わない) を読める別の表記 (`ディスコード`、`クライド`) に置き換えて送る。表示名を作る箇所と、送信の境界の両方で行い、どの呼び出し元の表示名でも拒否される語を送らない。送信が失敗したときは、HTTP の状態と Discord のエラーコードだけを要約として理由に添える (本文・表示名・Discord の説明文は入れない) |
| CC-RLYH-07 | webhook を用意する待ち (DB → キャッシュ → チャンネル取得 → 作成) には 20 秒の上限を付ける。超えたら理由 `webhook_timeout` を記録し、その待ちを捨てて null を返す。次の送信は新しくやり直し、固まった待ちを使い回さない。ボットが止まっている (`gateway_closed`) ことで捨てた発言も理由を記録する |

## 3. 理由の分類

| 分類 | 種別 | 意味 |
|---|---|---|
| `not_owned` | 想定内 | このボットが担当するセッションではない (本社と子会社の担当違い) |
| `inactive_session` | 想定内 | セッションまたは Discord の面が有効でない |
| `not_relayable` | 想定内 | 成功したツール・こだま・自動注入など、中継しない種類の発言 |
| `output_policy` | 想定内 | 部署の出力方針で止めた |
| `already_delivered` | 想定内 | すでに配達済み |
| `chat_from_discord` | 想定内 | Discord から入った発言のこだま |
| `chat_policy` | 想定内 | チャット投稿が出力方針で止まった |
| `no_layout` | 失敗 | ボットの面 (チャンネルの配置) がまだ用意できていない |
| `session_unknown` | 失敗 | 発言の対象セッションを引けない |
| `chat_row_missing` | 失敗 | 配達対象のチャット行が無い |
| `channel_unresolved` | 失敗 | 送り先のチャンネルを決められない |
| `no_webhook` | 失敗 | 送り先の webhook を用意できない |
| `webhook_timeout` | 失敗 | webhook を用意する待ちが上限 (20 秒) を超えた (CC-RLYH-07) |
| `gateway_closed` | 失敗 | ボットの接続が閉じている (停止中) ために、配達の入口へ届かなかった |
| `send_failed` | 失敗 | webhook の送信が失敗した。要約 (`http=400 code=50035` など) が付く (CC-RLYH-08) |
| `edit_failed` | 失敗 | 配達済みの発言の更新に失敗した |
| `dispatch_error` | 失敗 | 配達の処理が例外で終わった |

停止なのに失敗の分類が 1 件も無いときは、理由に `unknown_no_drop_record` を示す。これは
「記録された失敗の分類が無い (止まる箇所が分類の外か、プロセスの再起動で集計が消えた)」を意味し、
原因の断定ではない。

## 4. 見える場所

- `GET /v1/discord/relay-health`: セッションごとの状態 (`ok` / `pending` / `stalled`)、未配達の件数、最古の未配達の
  時刻、最後の配達の時刻、プロセス内の理由の集計。読み取り専用。
- 管理画面の「モニター」の「Discord 配達」: 同じ内容。停止のセッションを先に出す。
- 報告チャンネル: 停止になったときの 1 通 (CC-RLYH-05)。

## 5. 実装ファイル

| ファイル | 責務 |
|---|---|
| `src/discord/relay-health/drop-reasons.ts` | 理由の分類と、想定内・失敗の種別 |
| `src/discord/relay-health/drop-recorder.ts` | 理由の集計 (プロセス内) と、失敗の警告ログの間引き |
| `src/discord/relay-health/stall-policy.ts` | 停止判定の純関数 |
| `src/discord/relay-health/stall-repo.ts` | 保存済みの発言と配達記録から判定の材料を読む |
| `src/discord/relay-health/stall-snapshot.ts` | セッションごとの状態を 1 つにまとめる (API・画面・通知が共有) |
| `src/discord/relay-health/stall-notice.ts` | 通知の文面と、同じ停止の再通知を止める記録 |
| `src/discord/relay-health/stall-monitor.ts` | 周期の判定と通知の手順 |
| `src/api/relay-health.ts` | `GET /v1/discord/relay-health` |
| `web/src/pages/monitor/RelayHealthSection.tsx` | 管理画面の表示 |
| `src/discord/egress.ts`、`src/discord/bot.ts` | 配達が止まる箇所で理由を渡す |
| `src/discord/webhook-identity.ts` | webhook の表示名を作り、拒否される語を置き換える (CC-RLYH-08) |
| `src/discord/webhook-pool.ts` | webhook を用意する待ちに上限を付け、超えたら通知を出して待ちを捨てる (CC-RLYH-07) |

## 6. 復旧

- 通知だけを止める: 通知の周期を持たないので、再起動なしでは止められない。報告チャンネルの通知が不要なら、
  本 PR の `stall-monitor.ts` の起動 (bot.ts の 1 行) を外して戻す。判定と API は読み取りだけで副作用はない。
- 元に戻す: 本 PR を revert する。DB の変更 (migration) は無い。
