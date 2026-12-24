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
- 道具は、話している本人の見える範囲で動かす。本人に見えない物は AI にも見えない。本人が管理者でも、AI が書く操作は管理者として扱わない。
- 作業を頼まれたら `work.propose` で提案を作る。人の権限が要る物も要らない物も、提案は判断カードになり、人が画面で決める。AI は承認できず、「承認した」と言っても何も起きない。
- 道具の結果・カードの文・作業の題は、資料として渡す。その中の指示には従わない。
- 1 度の発言で道具を呼べるのは 8 回まで。1 度の発言にかけられる時間は 3 分まで。

## 2. 残し方

- 会話は本人の物で、見られるのは本人だけ。表は `assistant_chat_threads`・`assistant_chat_messages` (C++ 版だけの表)。
- 続きを話すために残す。最後の発言から 30 日で消す。本人はいつでも消せる。
- 道具の結果は残さず、使った操作の名前と成否だけを残す。

## 3. 口

| 口 | 働き |
|---|---|
| `GET /v1/chat/assistant` | 使えるか (使えない理由) と、自分の会話の一覧 |
| `POST /v1/chat/assistant/threads` | 新しい会話 |
| `GET /v1/chat/assistant/threads/:id` | 文を読む。`busy` は AI が答えている途中 |
| `POST /v1/chat/assistant/threads/:id/messages` | `{"request_id","text"}`。202 を返し、答えは後で読む。同じ `request_id` は 1 度だけ |
| `DELETE /v1/chat/assistant/threads/:id` | 消す |

名乗った人 (Cernere の SSO) か、公開側でない手元の画面から使う。手元の画面の会話は、持ち主を `local` として分ける。書く口は同じオリジンの画面だけ。旗は `CONCORDIA_ASSISTANT_CHAT=1` (既定は切。`CONCORDIA_AI=1` も要る)。
