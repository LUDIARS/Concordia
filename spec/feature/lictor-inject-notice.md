---
type: feature
title: "Lictor の inject 不達・起動保留をセッションスレッドへ知らせる"
service: concordia
domain: session-lifecycle
status: implemented
updated: 2026-12-01
---

# Lictor の inject 不達・起動保留をセッションスレッドへ知らせる {#SPEC-LICTOR-INJECT-NOTICE}

> 所属ドメイン: [`session-lifecycle`](../domains/session-lifecycle.domain.json)

## 目的

Cc が inject した依頼文が、 端末の入力欄に書かれたまま送信されない・起動直後の確認画面で保留されたままになると、
外からはセッションが無反応に見える (2026-11-30 neco「Cc/Lictor が途中で止まって無反応になる」)。
Lictor (#4413) はこの 2 つを session event に記録するようになったので、 Cc はそれをセッションの Discord
スレッドへ短く知らせ、 人が端末を見に行けるようにする。

## 入力 (Lictor → `POST /v1/sessions/:id/event`)

| kind | payload |
|---|---|
| `lictor.inject.unsubmitted` | `source`, `chars`, `forced_enter_count`, `waited_ms`, `provider` |
| `lictor.inject.held_startup` | `held_count`, `waited_ms`, `startup_dialog` |
| `lictor.inject.dropped` | `stage`, `reason`, `event_type`, `source`, `chars`, `provider` |

## 振る舞い

1. event はこれまでどおり session_events に記録する (通知はその後の付随処理)。
2. 対象の kind なら、 セッション metadata `lictor_inject_notice` (kind → 最後に知らせた時刻) を見て、
   同じ kind を `LICTOR_INJECT_NOTICE_WINDOW_SEC` (600 秒) 以内に知らせていなければ記録を更新し、
   `channel: "system"`・`session_id` 付きの投稿を 1 件作る。 egress がセッションのスレッドへ送る。
3. 文面は数値 (文字数・Enter 再送回数・待機秒・保留件数) と短い識別子 (source・確認画面の種別) だけ。
   識別子は `[A-Za-z0-9._:@-]{1,64}` に合うときだけ載せる。

## 不変条件

- INV-1: inject 本文・payload の任意文字列をスレッドへ流さない。
- INV-2: 同じセッション・同じ kind は抑止期間内に 1 回だけ投稿する。 記録を先に書き、 書けたときだけ投稿する。
- INV-3: 通知の失敗で event の記録と送り手への `ok` を落とさない。

## 境界

- 抑止はセッション単位・kind 単位。 不達と起動保留は別々に知らせる。
- この通知は確認画面に答えない・inject を送り直さない (人が端末で判断する)。起動時の依頼文の再送は
  [`launch-brief-delivery.md`](launch-brief-delivery.md) が扱う。

## 復旧

- 通知が出ない: session_events に kind が記録されているか、 metadata `lictor_inject_notice` の時刻を見る。
  抑止を外したいときはこのキーを消す。
- 通知が多すぎる: `LICTOR_INJECT_NOTICE_WINDOW_SEC` を広げる (コード定数)。

## 実装

| 層 | ファイル | 責務 |
|---|---|---|
| ドメイン (純関数) | `src/control/lictor-inject-notice.ts` | 文面・抑止の判定 |
| 配線 | `src/api/sessions/lictor-inject-notice-event.ts` | metadata 記録と system 投稿 |
| 配線 | `src/api/sessions/events.ts` | `POST /:id/event` から呼ぶ |

## 受入条件

- [x] 不達・起動保留の文面に数値と識別子が載り、 本文・任意文字列が載らない。
- [x] 同じ kind は抑止期間内に 1 回、 別の kind・期間後は通る。
- [x] 対象外の kind では何もしない。
