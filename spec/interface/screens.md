---
type: interface
title: "画面とチャットの API"
service: concordia
domain: http-interface
status: implemented
updated: 2026-12-25
---

# 画面とチャットの API

一覧と共通の決まりは [README.md](README.md)。画面のファイル、通知の購読、Cc の AI との会話、Actio のチャットの中継、
C++ 版が中身を持たない口、CLI と MCP の入口を載せる。

## screen.file

| 項目 | 内容 |
|---|---|
| 目的 | ブラウザが Web の画面のファイルを受け取る |
| 口 | `GET, HEAD`。ほかのどの口も取らなかった道だけがここへ来る |
| 認証と認可 | **入口**。公開側では画面のファイルも SSO を通った人だけに出す |
| 副作用 | なし |
| 旗 | `CONCORDIA_WEB_DIST` (画面のフォルダ)。無ければこの口は無く、404 になる。指した先に `index.html` が無ければ起動しない |
| 大きさ | 1 ファイル 32 MiB まで |

| 道 | 答え |
|---|---|
| フォルダの下にあるファイル | 200 でその中身。種類は拡張子で決め、知らない拡張子は `application/octet-stream` |
| フォルダ | その下の `index.html` |
| `/v1` で始まる道と `/health` | 404 `not_found` (JSON) |
| それ以外 (外へ出る `..`、フォルダの外を指すリンク、大きすぎるファイルも含む) | 200 で画面の `index.html`。画面の側の道とみなす |

`index.html` は起動のときに読んだ物をずっと返す。画面を作り直したら Cc を起動し直す。キャッシュのヘッダー (`cache-control`、`etag`) は付けない。
**`/api/…` のような知らない道も、画面があれば 200 の HTML になる。** 呼ぶ側は status だけで口の有無を決めない。

| 入力・状況 | 期待結果 |
|---|---|
| `/control/cards` | 200 で `index.html`。テスト済み: `web_static_test.cpp` |
| `/assets/%2E%2E/%2E%2E/secret.txt` | 外のファイルを返さない。テスト済み: `web_static_test.cpp` |
| `/v1/unknown` | 404。テスト済み: `web_static_test.cpp` |

## push.key

`GET /v1/push/vapid-public-key`。ブラウザが Web Push を購読するときに使う、Cc の公開鍵を読む (**入口**、副作用なし)。
応答は 200 で `public_key:文字列` (base64url)、`cache-control: no-store`。

`push.*` の口は、旗 `CONCORDIA_WEB_PUSH=1` が切なら、どれも 503 `web_push_unavailable`。知らない道と合わない method は 404 `not_found`。
受け入れケース: 公開鍵だけを返し、秘密鍵は出ない。テスト済み: `web_push_test.cpp`。

## push.subscribe

| 項目 | 内容 |
|---|---|
| 目的 | このブラウザを、管制カードの知らせの宛先にする |
| 口 | `POST /v1/push/subscriptions` |
| 認証と認可 | **入口**。`content-type` は `application/json` だけ。`sec-fetch-site` があれば `same-origin` だけ |
| 副作用 | 購読を 1 件書く。SSO で名乗った人なら、その人の購読として結ぶ |
| 大きさ | 64 KiB。超えると本文が無いのと同じ 400 |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `client_id` | 文字列 | 必須 | 1〜128 文字。ブラウザごとの ID |
| `subscription.endpoint` | 文字列 | 必須 | 2048 文字まで。https、既定のポート、公開の名前だけ (IP、`localhost`、`.local`、`.internal`、`.home.arpa` は不可) |
| `subscription.keys.p256dh`、`.auth` | 文字列 | 必須 | base64url。8〜512 文字 |

応答は 200 で `ok:true`。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `application/json required` | 415 | `content-type` が違う | - |
| `cross-origin subscription changes are forbidden` | 403 | 別のサイトから | Cc の画面から行う |
| 検査の結果の JSON (文字列) | 400 | 形が合わない。`invalid_body` ではない | 直して送る |
| `internal_error` | 500 | DB の誤り | 送り直す |

状態: 同じ `endpoint` なら上書きするので、送り直してよい。前に結んだ人は外れ、今の人に替わる。知らせが 5 回続けて届かず止めた購読も、送り直すと戻る。

| 入力・状況 | 期待結果 |
|---|---|
| 名乗らずに購読 | 200。持ち主の付いたカードは届かない。テスト済み: `web_push_test.cpp` |
| `endpoint` が `http` か手元の番地 | 400。テスト済み: `web_push_test.cpp` |

## push.unsubscribe

`DELETE /v1/push/subscriptions`。その `client_id` の購読だけを消す。認証、大きさ、エラーは `push.subscribe` と同じ。
本文は `client_id` と `endpoint` で、どちらも必須、値域は上と同じ。応答は 200 で `ok:true` (無くても、別の `client_id` の物でも同じ)。
状態: 送り直してよい。受け入れケース: 別の `client_id` の解除では消えない。テスト済み: `web_push_test.cpp`。

## assistant.overview

Cc の AI との会話。決まりと残し方は [cc-assistant-chat.md](../feature/cc-assistant-chat.md) にある。`assistant.*` の 5 つの口に共通する事を、ここに書く。

| 項目 | 内容 |
|---|---|
| 目的 | 画面が、AI を使えるかと、自分の会話の一覧を読む |
| 口 | `GET /v1/chat/assistant` |
| 認証と認可 | SSO で名乗った人 (持ち主は利用者 ID) か、公開側でない loopback の画面 (持ち主は全員で 1 つの `local`)。**鍵**では使えない。管理トークンを添えても、他人の会話は見えない |
| 副作用 | なし |
| 旗 | `CONCORDIA_ASSISTANT_CHAT=1` |

応答は 200。どの応答にも `cache-control: private, no-store` が付く。

| 項目 | 型 | 内容 |
|---|---|---|
| `available` | 真偽 | 今 AI を呼べそうか |
| `reason` | 文字列か null | 呼べない理由の文。`available` が true なら null |
| `threads[]` | `{id, title, updated_at:文字列, busy:真偽}` | 新しい順に 100 件まで。時刻は ISO 8601。`busy` は AI が答えている途中 |

5 つの口に共通するエラー。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `assistant_chat_disabled` | 503 | 旗が切 | - |
| `sign_in_required` | 403 | 名乗っていない公開側、loopback でない | サインインする |
| `host_not_allowed` | 403 | 手元の画面なのに、`Host` が知らない公開の名前 | `127.0.0.1` か `localhost` で開く |
| `cross_origin` | 403 | 書く口で、同じオリジンの画面だと確かめられない。SSO では `sec-fetch-site: same-origin` と `origin` の両方が要る | Cc の画面から行う |
| `not_found` | 404 | 知らない道、無い会話、他人の会話 | 一覧を読み直す |
| `method_not_allowed` | 405 | 合わない method | - |

受け入れケース: 他人の会話は 404、別のサイトからの書き込みは 403。テスト済み: `assistant_chat_test.cpp`。

## assistant.thread-create

`POST /v1/chat/assistant/threads`。空の会話を 1 つ作る。`content-type` は `application/json` が要るが、本文の中身は読まない。
応答は 201 で `thread:{id, title, created_at, updated_at, busy}`。`title` は、最初の発言が入るまで「新しい会話」。
共通のほかのエラーは 400 `invalid_request` (`content-type` が違う) だけ。

状態: **送り直すと会話がもう 1 つできる。** 空の会話は害が無く、30 日で消える。結果が不明なら一覧を読み直す。
受け入れケース: `content-type` なし → 400。テスト済み: `assistant_chat_test.cpp`。

## assistant.thread

`GET /v1/chat/assistant/threads/:id`。会話の文を読む。画面は `busy` の間 1.5 秒ごと、ふだんは 10 秒ごとに読む。

| 応答の項目 | 型 | 内容 |
|---|---|---|
| `thread` | `{id, title, created_at, updated_at, busy:真偽}` | - |
| `messages[]` | 配列 | 新しい方から 500 件を、古い順に |
| `messages[].id`、`.text`、`.created_at` | 文字列 | - |
| `messages[].role` | 文字列 | `user`、`assistant`、`notice` (答えられなかった理由の文) |
| `messages[].operations[]` | `{name, ok:真偽}` | AI が使った操作。発言には空の配列 |

エラーは共通のとおり。発言に `request_id` は付かないので、「自分の発言が届いたか」は同じ `request_id` で送り直して確かめる。
受け入れケース: 残るのは文と、操作の名前と成否だけ。テスト済み: `assistant_chat_test.cpp`。

## assistant.send

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | 話している人の発言を受け、AI の答えを会話に足す |
| 口 | `POST /v1/chat/assistant/threads/:id/messages` |
| 版 | 1 |
| 認証と認可 | `assistant.overview` と同じ。AI が使う道具は、本人に見える範囲だけで、人の権限が要る操作は動かない |
| 副作用 | 発言と答えを DB に残す。組織の API キーの費用がかかる。頼まれれば、提案 (`work.propose`)、カードの捌き (`cards.triage`)、動作確認の宣言 (`testing.claim`、`testing.release`) を書く |
| `waitMs` | 1000。発言を残した時点で `pending` を返せる |
| `timeoutMs` | 210000。1 度の発言の期限 180 秒 (待ちの列の時間を含む) に、期限の時点で動いている道具 1 つの分 30 秒を足した。今のコードは道具 1 つの長さに上限を持たない |
| `retainMs` | 2592000000 (30 日)。会話として残る |
| `durable` | `true`。ただし続きは動かさない。起動し直すと、途中の発言は「途中で止まりました」の知らせで終わる |
| `cancel` | `cooperative`。会話を消すと、次の区切りで止まる。取消だけの口は無い |
| 同時に進める数 | 1 つの会話で 1 つ、全体で 3 つと待ち 6 件。超えたら `busy` |
| 大きさ | 64 KiB |

### 要求

知らない欄は断る。

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `request_id` | 文字列 | 必須 | 1〜100 文字。会話の中で 1 度だけ。画面は発言ごとに作り、送り直しでは同じ値を使う |
| `text` | 文字列 | 必須 | 1〜8000 文字。空白だけは不可。鍵の形をした文字列を含むと断る |

### チェーンの形

```text
assistant-turn
├─ accept                         発言を残す
├─ answer      after accept       AI と道具の往復
│  └─ round × 往復の数 (上限 16、前の round を待つ)
│     ├─ ask                      AI へ 1 回聞く
│     └─ tool × AI が頼んだ数 (1 度の発言で合わせて 8、順に)   after ask
└─ save        after answer       答えか知らせを残す
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `accept` | - | 必須 | `request_id:文字列` | 拒否は応答のエラーで返す | 自分 (DB) | 上限 1 秒 |
| `answer` | `accept` | 任意 | なし (子の結果で分かる) | `child-failed`、`tool-limit` (再試行可) | 自分 | 上限 180 秒 (受けてから) |
| `round`。`key` は往復の番号 | 前の `round` | 必須 | なし | `child-failed` | 自分 | 残り時間 |
| `ask` | - | 必須 | `final:真偽` | 下の表 | Anthropic の Messages API (LLM) | 上限は残り時間 |
| `tool`。`key` は `<操作の名前>#<順番>` | `ask` か前の `tool` | 任意 | `ok:真偽, status:整数` | `tool-failed`。残る副作用は、読む操作なら `none`、書く操作の途中の例外なら `unknown` | 自分の口 (操作の一覧の `read` と `write`) | 上限はその口による |
| `save` | `answer` | 必須 | `role:"assistant" か "notice"` | `store-failed` (再試行不可) | 自分 (DB) | 上限 1 秒 |

`ask` の失敗と、今の知らせの文との対応。

| `error.kind` | `retryable` | 今の理由の符号 |
|---|---|---|
| `ai-unavailable` | 0 | `disabled`、`no_key`、`budget_unavailable` |
| `budget-refused` | 0 | `stopped`、`required_limit_missing`、`uncountable`、`org_tier`、`self_tier` |
| `model-refused` | 0 | `refusal`。この発言は後の会話に渡さない |
| `answer-too-long` | 1 | `stop_max_tokens` |
| `ai-failed` | 1 | `network`、`http_<status>`、`empty_answer` など。費用は見積もり額で確定する |
| `interrupted` | 1 | `cancelled` (会話を消した)、`stopping` (Cc が止まる) |

`ask` の待ちの途中で 180 秒を過ぎたら `ask` は `timed_out` とする。今の知らせの文は、このとき「3 分で…」ではなく、`network` と同じ「応答を受け取れませんでした」になる。

- 深さは 4。単位の数は最大 44 (根、`accept`、`answer`、`save`、`round` 16、`ask` 16、`tool` 8)。
- 期限を過ぎたら次の `ask` も `tool` も始めない。`ask` は残り時間で切るが、始めた `tool` は最後まで進む。
- `ask` と `round` が失敗したら、続きの `round` は始めない。`tool` の失敗は AI に伝え、往復を続ける。
- `answer` が失敗しても `save` は進め、理由の文を `notice` として残す。だから `answer` は任意とする。
- AI への要求は送り直さない (同じ依頼を 2 度払わない)。予算は `ask` ごとに通す。
- 途中の結果は使った操作の名前だけで、答えの文は `save` が終わるまで無い。道具の結果の中身は返さない。

### 応答とエラー

今の応答は、受け付けただけを返す。答えは `assistant.thread` で読む。

| status | 条件 | 本文 |
|---|---|---|
| 202 | 受け付けた | `request_id:文字列, accepted:true` |
| 200 | 同じ `request_id` をもう受けている。`text` が違っても前の発言のまま | 同じ |

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_request` | 400 | 形が合わない、`content-type` が違う、64 KiB を超える | 直して送る |
| `secret_shape` | 400 | 鍵の形をした文字列がある | 消して送る |
| `busy` | 409 | この会話が答えている途中、または全体が満杯 (見分けられない)。何も残さない | 時間を置いて同じ `request_id` で送り直す |

チェーンにしたときの `data` は `role` と `text` で、`succeeded` のときだけ入れる。AI が答えられなくても `save` が済めば根は `succeeded` で、`role` は `notice` になる。

### 状態と受け入れケース

| 今の状態 | 同じ `request_id` を送ると |
|---|---|
| まだ届いていない | 202 で始める |
| 答えている途中、終わった | 200。二重には動かない |
| 応答を失った | 同じ `request_id` と `text` で送り直す |
| 答えを残せなかった (DB の誤り) | 200。`busy` のままになり、始めてから 30 分を過ぎた後の片づけ (1 時間ごと) で「途中で止まりました」になる |
| Cc が起動し直した | 200。知らせ「途中で止まりました」が残っている。続けるには新しい `request_id` で送る |

道具の中の `work.propose` は、`request_id` と中身から決まる ID で送るので、AI が同じ提案を 2 度頼んでも 1 件になる。

| 入力・状況 | 期待結果 |
|---|---|
| 道具を使わずに 1 秒以内に答える (規定時間内) | 根は `succeeded`、push は無い (今は 202 の後に読む) |
| 道具を 3 つ使い 20 秒かかる (`pending` の後) | 1 秒で `pending`。`tool` の行が届き、最後に `save` が届く。今の形はテスト済み: `assistant_chat_test.cpp` |
| 3 回目の `ask` の前に予算が尽きる (途中で失敗) | `answer` は `failed`、`save` は `succeeded`、`role` は `notice`。使った操作の行は残る。今の形はテスト済み: `assistant_chat_test.cpp` |
| 3 分を過ぎる | `answer` は `timed_out`、`save` は `succeeded`。今の形はテスト済み: `assistant_chat_test.cpp` |
| 答えている途中で会話を消す | 続きを動かさず、何も書かない。テスト済み: `assistant_chat_test.cpp` |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | 上の口。202 を返し、`assistant.thread` を 1.5 秒ごとに読んで待つ |
| 今の相手 | `web/src/pages/chat/AssistantConversation.tsx` だけ |
| 変わること | 使っている操作と終わりが push で届き、読み続けなくてよい。失敗の理由が、文だけでなく `error.kind` で分かる |
| 並べて動かす間 | チェーンの HTTP での運び方が決まり、画面を移すまで、今の口を残す |

## assistant.thread-remove

`DELETE /v1/chat/assistant/threads/:id`。会話と文を消す。元には戻せない。本文は無い。応答は 200 で `ok:true`。エラーは共通のとおり。
答えている途中でも消せて、続きは次の区切りで止まる。それまでに AI が作った提案やカードは残り、かかった費用も戻らない。
状態: 2 度目は 404 になるが、消えているので成功とみなしてよい。受け入れケース: 途中で消す → 文も提案も残らない。テスト済み: `assistant_chat_test.cpp`。

## actio-chat.request

| 項目 | 内容 |
|---|---|
| 目的 | Actio が、チームの会社の Bot で Discord・Slack の決まった API を 1 つ呼ぶ |
| 口 | `POST /v1/actio-chat/request` |
| 認証と認可 | `Authorization: Bearer <共有秘密>` (`ACTIO_CHAT_SHARED_SECRET`)。通すのは決めた道だけで、チャンネルとワークスペースがチームの会社の物かを毎回確かめる |
| 副作用 | 書く操作なら、Discord・Slack に投稿やチャンネルができる |
| 大きさ | 200000 バイト |
| 同時に進める数 | 4。5 つ目は 429。専用の列で答える |

知らない欄は断る。

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `teamId` | 文字列 | 必須 | 1〜200 文字 |
| `platform` | 文字列 | 必須 | `discord`、`slack` |
| `workspaceId` | 文字列 | 必須 | 1〜100 文字。サーバーかワークスペースの ID |
| `path` | 文字列 | 必須 | 1〜2000 文字。下の表 |
| `method` | 文字列 | 必須 | `GET`、`POST`、`PATCH`。Slack は `POST` だけ |
| `body` | object | 任意 | 相手の API にそのまま渡す |

| `platform` | 通す `path` |
|---|---|
| `discord` | `GET /users/@me`、`GET /guilds/<workspaceId>/threads/active`、`GET, POST /guilds/<workspaceId>/channels`、`GET, PATCH /channels/<id>`、`GET, POST /channels/<id>/messages`、`GET /channels/<id>/messages/<id>`、`POST /channels/<id>/messages/<id>/threads`、`GET /channels/<id>/threads/archived/public` |
| `slack` | `auth.test`、`conversations.info`、`.history`、`.replies`、`.list`、`.create`、`.setTopic`、`.archive`、`chat.postMessage` |

応答は、相手の status と本文をそのまま返す (`retry-after` も写す)。**400、403、404、429 が Cc の物か相手の物かは、status では分からない。**
所属を確かめる呼び出し (最大 2 回、10 分は覚える) と本要求を合わせて 25 秒で切る。Actio の待ちは 35 秒である。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `Actio chat integration is not configured` | 503 | 共有秘密か DB が無い | 設定する |
| `unauthorized` | 401 | 秘密が合わない | - |
| `Payload Too Large` | 413 | 大きすぎる | - |
| `chat integration busy` | 429 | 同時に 4 つを超えた | 時間を置く |
| `invalid request`、`unsupported chat operation` | 400 | 形が合わない、通さない操作 | 直して送る |
| `chat credentials or team scope unavailable`、`guild mismatch`、`channel guild mismatch`、`Slack workspace mismatch` | 403 | 鍵が無い、別の会社の物 | 会社とチームの設定を直す |
| `channel unavailable`、`Slack identity unavailable` | 相手の status | 所属を確かめられない | - |
| `chat integration failed` | 503 | 届かない、25 秒を過ぎた、内部の失敗。**書く操作では結果が不明** | 相手の投稿の履歴で確かめる |

状態: Cc は送り直さず、送った物も覚えない。書く操作を送り直すと二重になりうるので、Actio が自分の操作の印で照らしてから決める。

| 入力・状況 | 期待結果 |
|---|---|
| 別のサーバーのチャンネル | 403。本要求は送らない。テスト済み: `actio_chat_test.cpp` |
| 同時に 5 つ | 429。テスト済み: `actio_chat_test.cpp` |

## actio-chat.review

`POST /v1/actio-chat/review`。TS 版では LLM がバックログの文を読んだ口。C++ 版の Cc は LLM のセッションを起こさないので、
認証・大きさ・同時の数を `actio-chat.request` と同じに確かめた後、本文を読まずに、いつも 503 `chat integration failed` を返す (副作用なし)。
Actio は 503 を「内容の確認ができない」として扱う。受け入れケース: 正しい秘密でも 503。テスト済み: `actio_chat_test.cpp`。

## services.discord

| 項目 | 内容 |
|---|---|
| 目的 | Cc が Discord へ送る物が、届いているか・滞っているかを見る |
| 口 | `GET /v1/discord/relay-health` |
| 認証と認可 | **閲覧** |
| 副作用 | なし。送り直しもしない |

| 応答の項目 | 型 | 内容 |
|---|---|---|
| `generatedAt` | 整数 | epoch 秒 |
| `graceSec`、`windowSec` | 整数 | 180 と 21600。滞りと呼ぶまでの猶予と、見る長さ |
| `summary` | `{ok, pending, stalled}` | 送り先の数 |
| `sessions[]` | 配列 | 送り先ごと。滞り、猶予内、正常の順 |
| `sessions[].sessionId`、`.label` | 文字列 | 台帳の名前か `channel:<ID>`。セッションの ID ではない (名前は TS 版の形)。`label` は空のことがある |
| `sessions[].state` | 文字列 | `ok`、`pending`、`stalled` |
| `sessions[].channelId`、`.oldestUndeliveredId`、`.oldestUndeliveredTs`、`.lastDeliveredTs` | 文字列か null、整数か null | 分からない、未配達が無い、まだ届いた物が無いとき null |
| `sessions[].undelivered`、`.skippedBeforeDelivery` | 整数 | 未配達の数、後の物が届いたので数えない数 |
| `sessions[].drops[]`、`totals[]` | `{reason, count, lastAt, lastDetail:文字列か null}` | `reason` は `send_failed`、`edit_failed` |
| `sessions[].likelyReasons` | 文字列の配列 | 滞りのときだけ入る。`reason` の値か `result_unknown`、`unknown_no_drop_record` |

共通のほかのエラーは 503 `relay_health_unavailable`。送信の成否はプロセスの中にだけ覚えるので、起動し直すと数え直す。
受け入れケース: 公開側の管理者でない要求 → 403、POST → 405。テスト済み: `relay_health_test.cpp`。

## inbox.list

承認インボックスの画面のための口。C++ 版は中身を持たない (人の判断は管制カードにある) ので、いつも空を返す (**入口**、副作用なし)。

| 口 | 要求 | 答え |
|---|---|---|
| `GET /v1/inbox` | 問い合わせの `client_id` (任意、1〜128 文字、制御文字は不可) | 200 で `count:0, active_count:0, items:[]` |
| `POST /v1/inbox/:key/read`、`POST /v1/inbox/:key/snooze` | 読まない | 503 `inbox item state is not available`。何も書かない。送り直しても同じ |

`client_id` が合わなければ 400 `invalid client_id (query)`。`/v1/inbox` の下のほかの道と、合わない method は 404 `not_found`。
受け入れケース: 空の `client_id` → 400、`read` → 503。テスト済み: `web_static_test.cpp`。

## 中身を持たない口

C++ 版の Cc はセッションも声の仕組みも持たない。画面が壊れないように、TS 版で中身が 1 つも無いときと同じ形を返す。
どれも **入口** だけで、副作用は無い。**空の一覧は「無い」ではなく「C++ 版の Cc は持っていない」という意味である。** 動いている作業は `sessions.list` (`GET /v1/monitor`) で見る。

| 名前 | 口 | 答え |
|---|---|---|
| `empty.sessions` | `GET /v1/sessions` | 200 で `sessions:[], limit:整数, offset:整数`。`limit` は 1〜500 に丸め (既定 200)、`offset` は 0 以上 (既定 0)。`status` などほかの問い合わせは読まない |
| `empty.sessions` | `GET /v1/sessions/:id` とその下 | 404 `not_found`。`…/fs/…` は `session not found` |
| `empty.session-logs` | `GET /v1/session-logs` | 200 で `root:null, total:0, total_matched:0, projects:[], entries:[]` |
| `empty.session-logs` | `GET /v1/session-logs/:id` | 404 `no_session_logs_dir` |
| `empty.instructions` | `GET /v1/instructions/history` (`CONCORDIA_CRON_AGENTS` が切のときだけ。入なら指令の口が先に答える) | 200 で `data:{instructions:[]}`。公開側からは 403 で、`error` は文字列でなく `{code:"local_only", message}` |
| `empty.stats` | `GET /v1/stat` | 200 で `items:[]` |
| `empty.stats` | `GET /v1/stat/:id` | 404 `session not found` |
| `empty.io` | `/v1/io` とその下。どの method も | 503 `io_unconfigured` |

`/v1/io` 以外の 4 つへの書き込み (セッションの登録や状態の報告など) は、どれも 404 `not_ported` と `detail` になる。
受け入れケース: 応答は TS 版の空の応答と同じ。テスト済み: `web_static_test.cpp`。

## concordia-cli

人とスクリプトが、端末から Cc の操作を使う入口。操作と欄は [操作の一覧](../feature/cc-interfaces.md#7-操作の一覧)、書き方と環境変数は [同じ文書の第 4 章](../feature/cc-interfaces.md#4-使い方) が正本である。

### HTTP の口との対応

`concordia-mcp` にも当てはまる。

- 1 つの操作が 1 つの要求になる。道の `:欄` は百分率の符号にし、問い合わせの欄は渡した物だけを付け、残りは JSON の本文に入れる。書く操作は、欄が無くても `{}` を送る。
- 入力は送る前に一覧の型で確かめる。合わなければ要求を送らない。
- 資格は 1 つだけ送る。`human` の操作は管理トークン、ほかは `CONCORDIA_CLIENT_TOKEN` (無ければ何も付けない)。鍵が無くても、同じ機械からなら **入口** と **閲覧** の口は通る。
- 鍵を付けた要求は、サーバーの側でも一覧と照らす。新しい CLI が足した欄を古い Cc へ送ると、403 `operation_not_listed` になる。
- 転送 (3xx) は追わず、送り直しもしない。

### 待ちの長さと、結果が不明なとき

| 所 | 長さ |
|---|---|
| CLI と MCP の接続 | 10 秒 |
| CLI と MCP の全体 | 120 秒 |
| サーバーの答えの期限 | 30 秒 (共通)。列で待つ時間を含む |

サーバーが先に 503 `handler_timeout` を返すので、CLI と MCP が 120 秒まで待つことは、ふつうは無い。**仕事はサーバーで続く。**
30 秒を超えうる操作は次のとおりで、どれも結果の確かめ方が決まっている。

| 操作 | 最長 | 確かめる操作 | 送り直すと |
|---|---|---|---|
| `prs.merge` (`cli` だけ) | Revisor のマージ 180 秒と、前後の確かめ | `prs.local`、`prs.records` | マージ済みなら `already_merged:true` で成功。まだ途中なら、もう一度マージを頼む |
| `confirms.start` (`cli` だけ) | 分単位 (`npm ci` と `npm run build` が各 15 分まで)。1 件ずつ順に動く | `confirms.list` | 終わった後に、同期とビルドを最初からやり直す |
| `confirms.ok`、`confirms.ng` (`cli` だけ) | 上と同じ列で待つ | `confirms.list` | 確かめてから決める |
| `prs.submit` | Revisor への要求が 1 回 15 秒まで、git が 1 回 5 秒まで | `prs.local` | 確かめてから決める |

| サーバーの答え | CLI の見え方 | MCP の見え方 | 意味 |
|---|---|---|---|
| 2xx | 標準出力に本文、0 | 本文の文字列 | 成功 |
| 503 `handler_timeout` | 標準エラーに「Cc が断りました (503)」、標準出力に `{"error":"handler_timeout"}`、1 | `isError`、`concordia call failed (503): {"error":"handler_timeout"}` | **断られたのではない。結果が不明** |
| 503 `busy` | 「Cc が断りました (503)」、1 | 同じ形で `busy` | 始まっていない。送り直してよい |
| そのほかの 4xx、5xx | 「Cc が断りました (番号)」、1 | 同じ形 | 4xx は断られた。5xx は口の節に従う |
| 届かない、120 秒を過ぎた、途中で切れた (読む操作) | 「Cc に届かないか、結果が分かりません」と `{"error":"unreachable","detail"}`、1 | `(0)` と同じ本文 | 送り直してよい |
| 同じ (書く操作) | 同じ文と `{"error":"result_unknown","detail"}`、1 | `(0)` と同じ本文 | 結果が不明。接続できなかっただけのときも、この語になる |

結果が不明な書く操作は、送り直し用の ID (`work.propose` の `request_id`、`desk.submit` の `client_request_id`) があれば同じ ID で送り直す。無ければ読む操作で確かめる。

### 終了コードと出力

| 終了コード | 条件 | 標準出力 |
|---|---|---|
| 0 | 成功。`help`、`catalog` も | 本文の JSON (字下げ 2) |
| 1 | Cc が断った、届かない、結果が不明 | 答えの JSON |
| 2 | 使い方の誤り (知らない操作、足りない欄、合わない値、引数なし)。要求は送っていない | なし |
| 3 | 人の確かめが無い (端末が無い、`y` 以外、管理トークンが空、画面からだけの操作)。要求は送っていない | なし |

文は標準エラーに出し、鍵と管理トークンはどちらにも出さない。配列の欄はカンマで分けるので、カンマを含む要素は渡せない (`--欄-file` でも同じ)。

| 入力・状況 | 期待結果 |
|---|---|
| 書く操作で応答が無い | 1 と `result_unknown`。テスト済み: `interfaces_test.cpp` |
| `human` の操作を端末なしで | 3。要求は送らない。テスト済み: `interfaces_test.cpp` |

## concordia-mcp

AI の道具として Cc の操作を見せる server。標準入出力で、1 行に 1 通の JSON-RPC 2.0 を話す。操作は `read` と `write` だけで、`human` は載せず、管理トークンは読まない。
要求の作り方、待ちの長さ、結果が不明なときの見え方は [`concordia-cli`](#concordia-cli) の節にある。

起動: `concordia-mcp [--groups a,b] [--read-only]`。環境変数は `CONCORDIA_BASE_URL` と `CONCORDIA_CLIENT_TOKEN`。

| 起動のとき | 動き |
|---|---|
| 鍵がある | `GET /v1/interfaces/self` で使える操作を聞き、道具を絞る。聞けなければ (Cc が止まっている、鍵が違う、旗が切) 標準エラーに `fatal` を出して 1 で終わる |
| 鍵が無い | 絞らずに全部を見せる。Cc が止まっていても起動する |
| 知らない引数、知らないグループ | 1 で終わる |
| 標準入力が閉じる | 0 で終わる |

権限は起動のときに 1 度だけ聞く。後で鍵の権限が変わったら、AI の側から繋ぎ直す。

| method | 答え |
|---|---|
| `initialize` | 知っている版 (`2025-11-25`、`2025-06-18`、`2025-03-26`、`2024-11-05`、`2024-10-07`) ならその版、ほかは `2025-11-25`。`capabilities` は `tools` だけ |
| `ping` | 空の object |
| `tools/list` | 道具の一覧。名前は `グループ_動作` (`-` も `_` にする)、`annotations.readOnlyHint` は `read` のとき true |
| `tools/call` | `content` に文 1 つ。中身は Cc の応答の JSON。失敗は `isError:true` |

| 失敗 | 形 |
|---|---|
| 知らない method | JSON-RPC の error `-32601` |
| `tools/call` に `name` が無い | JSON-RPC の error `-32603` |
| 知らない道具、入力の誤り | 成功の応答の中の `isError` で、文が `MCP error -32602: …`。要求は送っていない |
| Cc の失敗 | `isError` で、文が `concordia call failed (<status>): <本文>`。status は届かなければ 0 |
| 読めない行、`id` の無い通知、文字列でも整数でもない `id` | 何も返さない |

要求は 1 つずつ順に答える。Cc を待っている間は `ping` にも答えない。取消の通知は受けない。

| 入力・状況 | 期待結果 |
|---|---|
| 鍵の権限が `cards` だけ | 道具は `cards_list` と `cards_triage` だけ。テスト済み: `interfaces_test.cpp` |
| 入力が型に合わない | `isError`。Cc へ送らない。テスト済み: `interfaces_test.cpp` |
