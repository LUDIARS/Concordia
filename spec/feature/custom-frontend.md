---
id: CC-CUSTOM-FRONTEND
title: カスタマイズドフロントエンド (個人の画面。C++ 版)
type: feature
service: concordia
domain: custom-frontend
status: draft
---

# カスタマイズドフロントエンド (個人の画面。C++ 版)

> 所属ドメイン: [`custom-frontend`](../domains/custom-frontend.domain.json)。人のログインは [web-sso](web-sso.md)、使える操作は [cc-interfaces](cc-interfaces.md)、ワークフローの登録は [ana-workflow-live](ana-workflow-live.md)

もとの決定は 2027-01-01 の「基本部分は残しつつ「カスタマイズドフロントエンド」と定義した、ArtifactsやSitesで個別運用するスタイルが出来るようにしよう」「APIと通信設計と認証の基本的な設計や必要な設定は必ず実装し、その先のものは個人でカスタムできる。ウィジェットのようにAPIを乱用しなくていい。」「バックエンドが個別のフロントエンド通信を確認して繋ぐ感じ。管理者画面で誰が繋いでるか見れる。」。

## 1. 境目

| 層 | 持つ物 |
|---|---|
| 基本の画面 (Cc) | 判断カードの答え、承認、設定、ワークフローの採用と版の切り替え、接続の一覧 |
| 共通の土台 (Cc) | API、通信、認証、許可、上限、記録。定義・版・権限・状態・履歴の正本 |
| 個人の画面 (各自) | 見せる項目、並べ方、自分のループとワークフローの下書き。正本は置かない |

2027-01-01 に決まった事: 初めての画面は管理者の承認を待つ。使えるのは、まず組織の owner と admin だけ。承認とワークフローの開始は、Cc の画面だけで行う。

## 2. 不変条件

| ID | 守る事 |
|---|---|
| CC-FRONT-INV-01 | 承認された画面の、生きている接続と資格がそろわなければ、何も読めない |
| CC-FRONT-INV-02 | 人の権限が要る操作 (一覧の human) は、許可に書けず、名前を送っても行えない |
| CC-FRONT-INV-03 | 確かめは毎回 Cc の側で行う。画面が送る名前・役割・メールアドレスは、本人の証拠にしない |
| CC-FRONT-INV-04 | 画面の鍵 (relay) だけでは何も読めない。読めるのは、許した本人の範囲だけ |
| CC-FRONT-INV-05 | 資格・合言葉・鍵は SHA-256 だけを残す。記録にも出さない |
| CC-FRONT-INV-06 | 同じ人の同じ `requestId` は 1 回しか行わない。結果が分からない物は、自動でやり直さない |
| CC-FRONT-INV-07 | 下書きは、人が採用するまで何も動かさない。採用しても、動かす版は変わらない |
| CC-FRONT-INV-08 | 設定がそろわなければ口は開かない。専用の口から、画面・管理・ワーカー・連合の道は出ない |

## 3. つなぎ方

| 種類 | 道 | どの画面かの確かさ | 知らせ |
|---|---|---|---|
| `artifact` | 画面 → claude.ai のコネクタ → `POST /mcp` | 自己申告。AI が同じ道具を呼んでも区別できない | 届かない。30 秒以上あけて読む |
| `site` | 画面 (ブラウザ) → `/front/v1/…` | 発信元 (Origin) と戻り先 | WebSocket |
| `relay` | 画面 → 画面のサーバ側 → `/front/v1/…` | 画面の鍵と戻り先。Origin が付いていれば断る | WebSocket か、間をあけて読む |

`relay` は、サーバ側のコードを持つ置き場 (ChatGPT の Sites など) のための道。人ごとに、その人が Cc で許した資格を受け、サーバ側がその人の接続に使う。置き場が渡すメールアドレスの見出しは使わない。

## 4. つなぐ前の確かめと、管理者の画面

1. 使う人が `/fronts` で、名前・種類・許可を登録する。`site` と `relay` は発信元と戻り先も書く (戻り先は同じ発信元だけ)。
2. 管理者が承認する。
3. 使う人が `/fronts/authorize` で、その画面に自分の範囲を使わせることを許す。
4. 画面が `connect` を呼ぶ。確かめる順は、契約の版 → 登録と使ってよい人 → 来た道 → 承認。通れば接続を 1 つ作り、その接続の合言葉 (`session`) を返す。
5. 後の要求は、接続・資格・承認・来た道を毎回確かめてから通す。1 時間使わなければ、接続は終わる。

`/fronts` には、つながっている画面 (利用者・画面・種類・発信元・つないだ時刻・最後の通信・今の様子・許可)、登録、下書き、資格を持つ人、終わった接続が出る。`artifact` には「自己申告」と出す。操作は、承認・停止・切断・人の資格の取り消し・下書きの採用と見送り。

読むのは管理者か、公開側でない loopback。書くのは、公開ホストで Cernere にログインした owner / admin が、同じオリジンの画面から押した時だけ。管理トークン・クライアントの鍵・Cc の AI からは書けない。

## 5. API と通信 (契約 `cc-front/1`)

| 口 | 道具 | 中身 |
|---|---|---|
| `POST /front/v1/connect` | `front_connect` | `{contract, app, page?}` → `{connection, session, reads, writes, limits, nextInMs, screens, …}` |
| `POST /front/v1/sync` | `front_sync` | `{session, reads:[{key, op, input?}], known?:{key: mark}}` → `{results:[{key, state, mark, at, data?|error?}], nextInMs}`。`state` は `changed`・`same`・`failed` |
| `POST /front/v1/act` | `front_act` | `{session, requestId, op, input?}` → 操作の答え。2 回めは `repeated: true` を付けた前の答え |
| `POST /front/v1/close` | `front_close` | `{session}` |
| `GET /front/v1/live` | なし | WebSocket。最初に `{"type":"start","token","session","reads","known"}` を送る。`{"type":"changes","results"}` が届く。30 秒ごとに `{"type":"ping"}` を送る |
| `GET /front/v1/meta` | なし | 契約の版と上限 |

`op` は操作の一覧の read と write (AI に渡してもよい物だけ) と、`workflows.{list|parts|show|drafts|check|draft}`。許可は `グループ:read` か `グループ:write`。

- `sync` は、許可に無い読み取りが 1 つでもあると全部を断る。通信だけの部品 (`native/examples/custom_frontend/cc-front.js`) は、`connect` の答えの `reads` に無い物を頼まず、その物だけを読めないと画面に知らせる。
- 読んだ物は人ごとに短く覚える (答えが許可で変わる `events.list` は、許可ごとにも分ける)。Cc の中の台帳は 5 秒、外のサービスに聞く物は 60 秒。操作の後は捨てる。
- 1 回の `sync` は 12 件まで。読み取り 1 つの答えは 256 KB まで (越えたら `answer_too_large`)。
- 知らせ (WebSocket) は 1 回に 1 MB ほどまで。超えた分は、次の回に続きから送る。
- 行っている途中で落ちた操作は `unknown`、まだ行っている物と同じ `requestId` は `in_progress` (どちらも 409)。
- 接続ごとに、続けて 20 回、ならして 1 秒に 1 回。越えたら 429 と `retryAfterMs`。
- 切れた後は、同じ `known` を送れば抜けた分だけが届く。接続ごとの知らせは溜めない。
- 起きた事を時刻順に読むのは `events.list` ([event-feed](event-feed.md))。前の答えの `cursor` を次の `input.after` に入れると、その後の分だけが返る。要る許可は `events:read` と、見たい出来事の元の口の許可 (`cards:read`・`loops:read` など)。足りない許可は、答えの `sources` に出る。

## 6. 認証と権限

OAuth 2.1 の認可コードと PKCE (S256)。許す画面は Cc の公開ホスト (`/fronts/authorize`)、資格の口は専用の口 (`/oauth/token`・`/oauth/revoke`、案内は `/.well-known/oauth-…`)。

| 資格 | 長さ |
|---|---|
| 認可コード | 1 分。1 回。メモリだけ |
| 読み書きの資格 | 15 分 |
| 更新の資格 | 使うたびに替える。全体で `site` と `relay` は 12 時間、コネクタは 30 日 |

替えた後の古い更新の資格が来たら、その資格と接続を全部止める (30 秒以内の送り直しだけは通す)。`relay` は、資格の引き換えと更新に画面の鍵 (`client_secret`) も要る。鍵は持ち主が `/fronts` で作り、作り直すと前の資格は全部終わる。停止・人の資格の取り消し・鍵の作り直しは、引き換える前の認可コードも捨てる。知らせを読んでいる途中の接続も、読み終わりを待たずに切る。コネクタの client ID は `cc-claude`。

使える範囲は「その人が見られる範囲」「画面に承認した許可」「操作の一覧」の全部に入る物だけ。元の口には、クライアントの鍵で来た要求と同じ見え方で渡す。

## 7. ワークフローとループの作り方

画面が `workflows.parts` で部品を読み、`workflows.check` で直す所を受け、`workflows.draft` で定義のデータを出す。編集の役割 (`workflow-editor`) を持つ人が `/fronts` で採用すると、その人の名前で新しい版になる。動かす版は「ワークフロー」の画面で選ぶ。形は `/v1/ana/workflows` が受ける物と同じ。運営エンジンを公開ホストに開いていなければ、`workflows.*` は `workflows_not_open`。

## 8. 設定

| 設定 | 意味 |
|---|---|
| `CONCORDIA_FRONT_URL` | 個人の画面がつなぐ公開の URL (`https://名前`)。Cc の画面とは別の名前 |
| `CONCORDIA_FRONT_PORT` | 127.0.0.1 で待つ port。入り口だけがここへ渡す |

2 つともあれば開き、無ければ何も変わらない。`CONCORDIA_DB_PATH` と Cernere のログインが要る。表は `front_apps`・`front_passes`・`front_used_refresh`・`front_connections`・`front_acts`・`front_drafts`。戻す時は設定を外す。表が残っても、ほかの機能は読まない。

## 9. 残る事

- 本物の claude.ai のコネクタ・Cernere・CloudFront・Sites からの接続は、まだ試していない。
- 組織を離れた人の資格は、管理者が取り消すまで (長くて 30 日) 残る。
- 同じ人の別の Artifact は、同じ範囲を読める。
- 画面は、実際のブラウザーでまだ見ていない。
