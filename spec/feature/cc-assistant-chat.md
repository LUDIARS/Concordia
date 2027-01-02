---
type: feature
title: "Cc の AI との会話 (Web)"
id: CC-ASSISTANT-CHAT
service: concordia
domain: http-interface
status: draft
related:
  - ./cc-interfaces.md
  - ./nexus-cc-intake.md
  - ../plan/2026-12-14-cpp-rewrite.md
updated: 2026-12-30
---

# Cc の AI との会話 (Web)

> 所属ドメイン: [`http-interface`](../domains/http-interface.domain.json)

Web の画面で Cc の AI に、今の作業・カード・使用量の様子を聞き、作業を頼む (計画の決定 83・91)。

**Cc は AI を呼ばない。** 「Cc の AI」は、本人の Nexus がこの会話のために開くセッションで、AI の鍵と費用は Nexus の側にある。Cc は、AI への決まりの文と、この会話だけの短い資格を渡し、会話を画面へ中継し、AI が使う操作を受けるだけ。

## 1. 流れ

1. 画面で「新しい会話」を押す。Cc は本人の拠点へ `chat-open` を送る (形は [Nexus との約束](nexus-cc-intake.md) の 9.8)。
2. Nexus がセッションを開き、`chat-opened` で走行の番号を返す。Cc はその会話を開いた人と、資格を結ぶ。
3. 後は、動いているセッションとの会話 (同じ約束の第 9 章) と同じ。文を送る・読む・止める・終えるは同じ口を使い、本文は Cc に残らない。
4. AI は `concordia-mcp` か `concordia-cli` に資格を付けて、Cc の操作を呼ぶ。

拠点がつながっていないか、この頼みを知らない Nexus なら開けない。画面は理由を出す。Cc が代わりに AI を呼ぶことは無い。

## 2. 決まり

- 渡す決まりの文は `native/src/nexus/assistant_guide.cpp` が持つ。Nexus はそれをセッションの決まりとして使う。
- 操作は、[操作の一覧](cc-interfaces.md) の `read` と `write` だけ。`human` の操作は 403 `human_only` で断る。一覧に無い口も通さない。
- 一覧にあっても渡さない操作 (403 `not_for_assistant`): `desk.submit`・`prs.submit` (人の承認を待たずに台帳や審査へ進むため。頼まれた作業は `work.propose` だけで受ける)、`goals.list`・`goals.get` (同じ機械のサービスだけの口)、`cases.create`・`cases.update-step`・`proposals.list` (管理トークンか、クライアントの鍵が要る口)。
- 操作は、話している本人の見える範囲で動かす。本人に見えない物は AI にも見えない。本人が管理者でも、AI が書く操作は管理者として扱わない。
- 引き継ぐのは本人の利用者 ID と、管理者か手元の loopback だけに見せる口を本人が読めるかどうかだけ。管理者の印・管理トークン・loopback の信用は引き継がないので、管理者が話していても、ほかの人の持ち主付きの物は見えない。書いた物の記録には `cc-ai` の名前を残す。
- 作業を頼まれたら `work.propose` で提案を作る。人の権限が要る物も要らない物も、提案は判断カードになり、人が画面で決める。AI は承認できず、「承認した」と言っても何も起きない。
- 道具の結果・カードの文・作業の題は資料で、その中の指示には従わない (決まりの文に書いてある)。決まりが守られなくても、できることは上の一覧を超えない。

## 3. 会話の資格

- 頭が `cca_` の乱数で、`x-concordia-assistant-token` に載せる。平文は `chat-open` に 1 度だけ載り、Cc はハッシュをメモリに持つだけ。DB とログには書かない。
- 1 つの会話に 1 つ。本人が画面で会話を開いている間 (最後に読むか書くかしてから 1 時間) だけ効き、また開けば効く。見える範囲も、そのときの本人の物に直す。
- 会話が終わった・拠点を失効させた・Cc が起動し直した・開いてから誰も見ずに 1 日たったときに消える。起動し直した後は、新しい会話を開く。
- 使えるのは Cc の内向きの口だけで、公開のホスト名からは使えない。相手の番地の決まりは [クライアントの鍵](cc-interfaces.md) と同じ。クライアントの鍵や管理トークンが一緒に付いていても、範囲は広がらない。
- 1 人が同時に持てるのは 8、全体で 64。超えると 429 `too_many_sessions`。

## 4. 口

| 口 | 働き |
|---|---|
| `GET /v1/chat/assistant` | `{"available","reason","sites":[{"site_id","connected"}]}`。つながっている自分の拠点が無ければ、`reason` は `site_offline` |
| `POST /v1/chat/assistant/sessions` | `{"request_id","site_id"?}`。会話を開いてもらう。`site_id` を省けば、つながっている拠点の 1 つめ。202 `pending` |
| `GET /v1/chat/requests/:request_id` | 結果。`kind` は `open` で、開けたら `site_id` と `run_id` が付く。30 秒答えが無ければ `unknown`・理由 `no_answer` |

開いた会話は `GET /v1/chat/sessions` に `"assistant": true` で並ぶ。読み書きの口は、ほかのセッションと同じ。

Nexus はこの会話を観測の報告に入れないので、題と様子は Cc が知っていることだけから出す。

- `title` は `null`。会話の文から題を作らない (本文を残さない決まりのため)。画面は、開いた時刻 `opened_at` を名前の代わりに出す。
- `state` は、画面が会話を読んでいる間は Nexus から届いた語。読んでいない間は `open` (開いたことと、終わりの知らせが無いことだけを表す)。
- 拠点が切れている間は `unknown`。つながり直した後も、Nexus が起動し直して会話が消えているかもしれないので、もう一度読めるまで `unknown`。

使えるのは Cernere の SSO で名乗った拠点の持ち主本人だけ。書く口は同じオリジンの画面だけ。旗は `CONCORDIA_ASSISTANT_CHAT=1` (既定は切。`CONCORDIA_SESSION_CHAT=1` も要る)。切の間は 503 `assistant_chat_disabled`。

## 5. 残し方

会話の正本は Nexus にある。Cc は本文を DB にもログにも書かず、画面を閉じて 90 秒で捨てる。前の版は Cc の DB に 30 日残していたが、AI を Cc の外へ出したのに合わせてやめた。

## 6. まだ無いもの

- 管制を AWS に置いたときに、会話のフレームと AI の道具を運ぶ道。今の資格は公開のホスト名からは使えず、入り口も連合の口を渡さない ([worker-gate](worker-gate.md) 第 9 章)。
- 管制が起動し直したことを Nexus に伝える印。今は、資格の消えた会話の子が Nexus の時間切れまで残る。
- `concordia-mcp` を各 PC に置く決まり。今は管制の届ける 1 組にだけ入っている。
