---
title: 出来事の一覧
type: feature
id: CC-EVENT-FEED
service: concordia
domain: event-feed
status: draft
---

# 出来事の一覧 (C++ 版)

> 所属ドメイン: [`event-feed`](../domains/event-feed.domain.json)。個人の画面からの読み方は [custom-frontend](custom-frontend.md)、操作の一覧は [cc-interfaces](cc-interfaces.md)

Cc の中で起きた事を、時刻順に 1 つの口から読めるようにする。前に読んだ所から後だけを読めるので、画面は元の口を 1 つずつ読み直さなくてよい。

利用者の指示 (原文、2027-01-01): 「イベントログの口を足す」「ウィジェットのようにAPIを乱用しなくていい。」

## 1. 守ること

- **読むだけ。** 元の台帳へは書かない。書くのは自分の表 2 つだけ。
- **分からない事は出さない。** Cc が見ていない出来事や、いつ起きたか言えない物を、それらしく作らない。見て気付いた時刻しか分からない物は `exact: false` にする。
- **元の口で見られない物は見せない。** 個人の画面と鍵には、`events:read` に加えて、元の口の許可がある物だけ (第 3 章)。
- **文を残さない。** カードの文・会話・コマンド・ファイルの道・クラウドの入力と答えは、この表に入れない。残す文は PR の題とサービスの名前だけで、鍵に見える物が混ざった題は捨てる。
- **ワークフローを名指しにしない。** ループの段は元の台帳にある名前のまま写し、見せる名前は段の表 (`native/src/loops/definitions.cpp`) から引く。
- 既定で動く (項目11)。`CONCORDIA_EVENT_FEED=0` で切ると表も作らず、口は 503 `event_feed_unavailable`。安全条件: `CONCORDIA_DB_PATH` が無ければ未設定のときは静かに切れ、明示 `=1` のときだけ起動を止める。`1`・`0` 以外は起動しない。

## 2. なぜ表を足すか

元の記録は機能ごとに分かれていて、番号も別々なので、「ここまで読んだ」を 1 つの印で言えない。走行とサービスは今の様子しか持たず、過去が残っていない。カードは今の行だけなので、閉じて開き直した事が後から分からない。そこで、起きた事を 1 本の続き番号で並べる表を足す。

| 表 | 中身 |
|---|---|
| `event_feed` | 出来事。足すだけで書き換えない。続き番号・種類・出どころ・時刻・拠点・プロジェクト・元の台帳の ID・決まった語 |
| `event_feed_marks` | 前に見た様子 (動いている走行・サービスの上げ下げ・開いたカードと PR) と、元の台帳をどこまで読んだか |

## 3. 出せる出来事と、見せる範囲

| 種類 | 出どころ | 元 | 要る許可 | 見える人 | 時刻 |
|---|---|---|---|---|---|
| `session.started`・`session.ended` | `nexus` | 拠点の Nexus の走行の報告 | `sessions:read` | 管理者と、その拠点の持ち主 | 報告の時刻 (`exact: false`) |
| `session.started`・`session.ended`・`session.lost` | `cloud` | クラウドで 1 回動かす走行の台帳 | `session-runs:read` | 管理者・手元・許可のある画面 | 起きた時刻 |
| `pr.merged` | `github` | `pr_records` | `prs:read` | 入れた人の全員 | マージの時刻 |
| `pr.merged` | `revisor` | Revisor の PR の一覧 | `prs:read` | 入れた人の全員 | PR の更新の時刻 (`exact: false`) |
| `service.stopped`・`service.recovered` | `excubitor` | 稼働の表 | `services:read` | 管理者・手元・許可のある画面 | 確かめた時刻 (`exact: false`) |
| `service.unreachable`・`service.recovered` | `hub` | Hub の表 | `services:read` | 入れた人の全員 | 気付いた時刻 (`exact: false`) |
| `card.raised`・`card.closed` | `cards` | `control_cards` | `cards:read` | カードの今の持ち主と管理者。持ち主の無い物は全員 | 起きた時刻 |
| `loop.moved` | `loops` | `loop_steps` | `loops:read` | 管理者・手元・許可のある画面 | 記録の時刻 |
| `guard.denied`・`guard.warned` | `hooks` | `nexus_hook_events` | `hooks:read` | 管理者と、その拠点の持ち主 | 起きた時刻 |

補いの語 (`detail`):

- 走行の終わりの `result`: `ended`・`archived`・`gone` (全部の一覧から消えた)。クラウドは `succeeded`・`failed`・`cancelled`・`expired`。前に終わった走行がまた動いたら `resumed: true`。
- カード: 開き直しは `reopened: true`、破棄は `discarded: true`。理由は決まった語だけ。文の理由は残さない。題は、読む時に元の表から引く。
- ループ: `from`・`to` は段の名前と見せる名前。`reason` は `advanced`・`went_back`・`new_lap`・`changed`。初めて見た段 (`first_seen`) は、移ったのではないので出さない。

### 出せない物

- **この台帳を作る前の出来事。** さかのぼって足さない。初めて見た走行・サービス・カードは、前からそうだったのかもしれないので、様子だけを覚える。
- 拠点の報告と報告の間に始まって終わった走行。見て回る間 (サービスは 60 秒、Hub は 10 秒) に止まって戻ったサービス。
- サービスが止まったわけ。元の表に無い。
- 報告が途絶えた拠点。走行が終わったとは言えないので、何も出さない。
- クラウドの走行のうち、始まる前に取り消された物と期限切れ。始まっていない。
- Lictor を通した古いセッションの表 (`sessions`)。管理トークンを持つ手元だけの物で、画面から読める範囲に当たらない。
- 元の機能が切の物。`sources` に `off` と出る。ループは `CONCORDIA_LOOPS` が切でないこと、AI の制止は `CONCORDIA_NEXUS_HOOK_LOG=1`、GitHub のマージは PR の見回りが要る。

同じ PR が GitHub と Revisor の両方にある時は、番号の付け方が違う別の記録なので、2 つのまま出す。同じサービスを Excubitor と Hub の両方が見ている間は、Excubitor の分だけを出す。

## 4. 台帳

`app/event_feed_runtime` が元を見て写す。画面と口はこの台帳だけを読むので、開くたびに元へは行かない。

- Cc の DB の台帳: 10 秒ごとに、ほかの接続の書き込みがあったかを `PRAGMA data_version` で見る。あったときと、60 秒たったときだけ読む。
- Hub の表: 10 秒ごと。届かなくなって 2 分たったら、届かなくなった時刻で出す。1 回落ちただけでは出さない。
- Excubitor と Revisor: 60 秒ごと。Revisor は、PR が変わった知らせでも読む。Revisor の一覧は、ループの見える化と同じ 1 回の読み取り (30 秒) を使う。
- 走行: 拠点の報告が届いた時。古くて観測の写しに入らなかった報告は見ない。
- 出来事ごとの鍵で、同じ物は 1 度だけ残す。Cc を起動し直しても、前に見た様子から続く。止まっていた間に元の台帳へ残った物は、起動の後に入る。
- 元の 1 つが読めなくても、ほかは進める。読めない間は `sources` に `unreadable` と出し、残っている分は見せる。

残す期間は 30 日 (`CONCORDIA_EVENT_FEED_RETENTION_DAYS` で 1〜3650)。AI の制止は、フックの記録の期間 (`CONCORDIA_NEXUS_HOOK_LOG_RETENTION_DAYS`) の方が短ければ、それに合わせる。期間を過ぎた物は読む時にも出さず、1 時間ごとに消す。多くても 50,000 件で、超えた分は古い方から消す。消した物は、元の台帳に残っていても写し直さない。拠点を失効させたら、その拠点の走行の出来事も消す。

## 5. 口

`GET /v1/event-feed?after=<印>&limit=<1〜200。既定 50>`。GET と HEAD だけ。応答は `private, no-store`。操作の一覧では `events.list`。

```json
{
  "events": [{
    "id": "42", "at": 1798761600000, "exact": true,
    "kind": "loop.moved", "origin": "loops",
    "project": "Cc", "site": null, "subject": "元の台帳の ID", "title": "見せる名前か null",
    "detail": {"workflow": "…", "workflowTitle": "…", "from": {"code": "…", "label": "…"}, "to": {"code": "…", "label": "…"}, "reason": "advanced", "lap": 1}
  }],
  "cursor": "1798761600000-42", "more": false, "continued": true,
  "sources": [{"origin": "cards", "state": "on", "grant": "cards:read", "kinds": ["card.raised", "card.closed"]}],
  "keepDays": 30
}
```

- `events` は、起きた時刻の新しい順。遅れて届いた物があるので、`id` の順とは限らない。
- `after` が無ければ、最近の分。あれば、その印の後の分だけを、古い方から `limit` 件ずつ。`more` が true なら、返った `cursor` ですぐ続きを読める。
- `cursor` は、見せた物だけで進む。見せられない出来事が増えた事は、印からは分からない。
- `continued` が false なら、その印からは続けられない (読まない間に消えた・表を作り直した)。返るのは最近の分なので、画面は持っている分を捨てて入れ替える。
- `sources` の `state` は、`on`・`off` (この Cc では記録していない)・`not_granted` (画面か鍵に、`grant` の許可が無い)・`not_yours` (見てよい範囲が無い)・`unreadable` (いま元を読めていない)。

個人の画面では、まとめ読み (`sync`) の `input.after` に前の `cursor` を入れる。何も起きていなければ `same` だけが返る。Cc の側の短い写しは、画面の許可ごとに分ける。

## 6. まだしないこと

- 出来事が起きた事を、外へ知らせること。知らせは、今ある Discord と Web Push と、個人の画面の WebSocket のまま。
- 出来事から、人の操作 (承認・開始・再起動) をすること。
- TS 版に同じ口を足すこと。
