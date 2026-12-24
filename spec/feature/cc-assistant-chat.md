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
updated: 2026-12-24
---

# Cc の AI との会話 (Web)

> 所属ドメイン: [`http-interface`](../domains/http-interface.domain.json)

Web の画面で Cc の AI に、今の作業・カード・使用量の様子を聞き、作業を頼む (計画の決定 83)。

## 1. 決まり

- AI は `ai::Caller` の口だけで呼ぶ。組織の API キーで、費用の予算を必ず通す。鍵が無い・予算が無いときは、理由を画面に出して呼ばない。
- AI が使える道具は、[操作の一覧](cc-interfaces.md) の `read` と `write` だけ。`human` の操作は道具として渡さない。
- 道具は `cc_read` と `cc_write` の 2 つにまとめ、操作の名前と欄を説明に 1 行ずつ並べる (1 操作 1 道具だと定義が 2 倍以上になり、要求のたびに費用になる)。入力は動かす前に一覧の型で確かめ、違えば形を添えて返す。
- 一覧にあっても渡さない操作: `desk.submit`・`prs.submit` (人の承認を待たずに台帳や審査へ進むため。頼まれた作業は `work.propose` だけで受ける)、`goals.list`・`goals.get` (同じ機械のサービスだけの口)、`cases.create`・`cases.update-step` (管理トークンが要る口)。
- 道具は、話している本人の見える範囲で動かす。本人に見えない物は AI にも見えない。本人が管理者でも、AI が書く操作は管理者として扱わない。
- AI の操作は HTTP の外へ出ずに同じ口をたどる。引き継ぐのは本人の利用者 ID と、管理者か手元の loopback だけに見せる口を本人が読めるかどうかだけ。管理者の印・管理トークン・loopback の信用は引き継がないので、管理者が話していても、ほかの人の持ち主付きの物は見えない。書いた物の記録には `cc-ai` の名前を残す。
- 作業を頼まれたら `work.propose` で提案を作る。人の権限が要る物も要らない物も、提案は判断カードになり、人が画面で決める。AI は承認できず、「承認した」と言っても何も起きない。
- 道具の結果・カードの文・作業の題は、資料として渡す。その中の指示には従わない。
- 1 度の発言で道具を呼べるのは 8 回まで。1 度の発言にかけられる時間は、受けてから 3 分まで。
- 予算は AI への 1 回の要求ごとに通す。途中で尽きた・上限に達した・断られたときは、理由を知らせ (`notice`) の文にして終える。
- 同時に答えるのは全体で 3 つ、待ちは 6 件まで。

## 2. 残し方

- 会話は本人の物で、見られるのは本人だけ。表は `assistant_chat_threads`・`assistant_chat_messages` (C++ 版だけの表)。
- 続きを話すために残す。最後の発言から 30 日で消す。本人はいつでも消せる。
- 道具の結果は残さず、使った操作の名前と成否だけを残す。次の発言で AI に渡すのは、前の発言と答えの文だけ (新しい方から 30 件・4 万文字まで。知らせと、モデルが断った発言は渡さない)。
- 答えている途中で Cc が止まった・起動し直したときは、「途中で止まりました」の知らせを残す。
- 明らかな鍵の形がある発言は、受けずに断る。

## 3. 口

| 口 | 働き |
|---|---|
| `GET /v1/chat/assistant` | 使えるか (使えない理由) と、自分の会話の一覧 |
| `POST /v1/chat/assistant/threads` | 新しい会話 |
| `GET /v1/chat/assistant/threads/:id` | 文を読む。`busy` は AI が答えている途中。文の `role` は `user`・`assistant`・`notice` |
| `POST /v1/chat/assistant/threads/:id/messages` | `{"request_id","text"}` (1〜8000 文字)。202 を返し、答えは後で読む。同じ `request_id` は 1 度だけで、二度目は 200。答えている途中か、全体が混んでいるときは 409 `busy` |
| `DELETE /v1/chat/assistant/threads/:id` | 消す |

名乗った人 (Cernere の SSO) か、公開側でない手元の画面から使う。手元の画面の会話は、持ち主を `local` として分ける。書く口は同じオリジンの画面だけ。旗は `CONCORDIA_ASSISTANT_CHAT=1` (既定は切。`CONCORDIA_AI=1` と `CONCORDIA_DB_PATH` も要る)。

失敗は `{"error"}` で返す: 503 `assistant_chat_disabled`、400 `invalid_request`・`secret_shape`、403 `sign_in_required`・`cross_origin`、404 `not_found` (他人の会話も同じ)、409 `busy`。クライアントの鍵では使えない (操作の一覧に入れない)。
