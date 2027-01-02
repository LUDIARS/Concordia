---
id: CC-FEDERATION-JOIN
title: 拠点からの接続の申請 (C++ 版)
type: feature
service: concordia
domain: federation-join
status: draft
---

# 拠点からの接続の申請 (C++ 版)

> 所属ドメイン: [`federation-join`](../domains/federation-join.domain.json)。つながった後の枠と台帳は [federation-task-assignment](federation-task-assignment.md)、人のログインは [web-sso](web-sso.md)、Nexus の側は Nexus の `spec/feature/control-join.md`

まだ登録の無い拠点 (クラウドの Nexus など) が自分から接続を申請し、人が Cc の画面で認めたら、その拠点だけが 1 度だけ資格を受け取り、新しい WebSocket でつながる。人が資格の値を写して渡す事は無い。

もとの決定は 2027-01-01 の「初回アクセス → Cc上で人間の認可 → トークン発行 → 必ず接続を貼り直す」「接続用トークンはdotsが正式な経路で自動取得してよい」。

## 1. 前からある物と、足した物

| 役目 | 前からある物 (そのまま使う) | 足した物 |
|---|---|---|
| 拠点の台帳、資格の照合・取り消し | `federation_sites` と `federation::SitesRepo` | 申請から入った拠点の `scope` (任せた範囲) |
| 管理者が自分で拠点を登録する | `POST /v1/federation/sites` | 無し。申請からは使わない |
| 人の確かめ | `person_on_screen` (ワーカーのトークンの申請と同じ物を 1 つにまとめた) | 無し |
| 画面の並び | `web/screen_bar` | 「接続の申請」(`/joins`) |
| WebSocket の枠・台帳・会話 | `federation/listener` ほか | 公開の入り口用の別のポートと、`scope` の確かめ |
| 申請、認可との結び付け、1 度だけの受け取り | 無かった | `federation_join/` |

ワーカーのトークンの申請 ([worker-gate](worker-gate.md)) は、同じ流れだが、拠点の台帳に入らず、つなぐ先も違うので、台帳は分けてある。

## 2. 口

TLS は前に置く入り口 (Cloudflare のトンネルなど) が終わらせ、同じ機械の 127.0.0.1 へ渡す。どちらの口も、Cc の画面・管理・内側の連合の口とは別の番号で、127.0.0.1 だけで待つ。

| 道 | 渡す先 | 役目 |
|---|---|---|
| `POST /federation/join` | 申請の口 | 申請する |
| `POST /federation/join/status` | 申請の口 | 自分の申請の様子を聞く。`withdraw` を付ければ、やめる |
| `POST /federation/join/claim` | 申請の口 | 認められた申請の資格を、1 度だけ受け取る |
| `GET /federation/ws` (WebSocket) | 接続の口 | 受け取った資格でつなぐ |

ほかの道は 404。申請の番号・鍵・資格は、URL に入れない。

Cc が自分で確かめ、自分で持つ上限:

| 確かめ | 申請の口 | 接続の口 |
|---|---|---|
| 名前 | `Host` が公開の名前と同じ | 同じ |
| ブラウザ | `Origin` があれば 403 | `Origin` があれば 404 |
| 外の相手の番地 | `cf-connecting-ip` が 1 つだけで、番地の形であること。だめなら 403 | 同じ |
| 資格 | 本文の鍵 (第 4 章) | `authorization: Bearer` と `x-concordia-site-id`。101 を返す前に確かめ、だめなら 401 |
| 大きさ | 本文 4 KiB、見出し 8 KiB | 見出し 8 KiB、hello まで 8 KiB、つないだ後 64 KiB |
| 時間切れ | 10 秒 | 開くまで 10 秒、hello まで 10 秒、50 秒何も無ければ切る (25 秒ごとに ping) |
| 回数 (相手ごと) | 申請は 3 回まで続けられ、20 秒に 1 回戻る。答えを待つ申請は 3 件。鍵の合わない要求は 30 回、1 秒に 1 回戻る | 失敗は 5 回、12 秒に 1 回戻る。超えたら 429。正しい資格は数えない |
| 回数 (全員) | 申請は 6 回まで続けられ、10 秒に 1 回戻る。答えを待つ申請は 20 件 | 資格を確かめる前の接続は 64 本 |
| 回数 (申請ごと) | 様子を聞くのは 5 回まで続けられ、2 秒に 1 回戻る | |

相手の番地は、回数を数えるためだけに使い、DB にも記録にも書かない。IPv6 は /64 を 1 つの相手とみなす。番地の見出しが無い・形が違う・重なっている要求は受けない (1 つの相手にまとめて数えると、その中の 1 人がほかを止められるため)。内側の口では、この見出しを読まない。

公開の接続の口を通れるのは、申請から入った拠点だけ。管理者が登録した拠点は、今までどおり内側の口からつなぐ。

### 契約 `cc-federation-join/1`

要求も答えも JSON で、`contract` にこの名前を入れる。相手は、この名前の無い答え (転送、ログインの画面) を Cc の答えとみなさない。

| 道 | 要求 | 答え |
|---|---|---|
| 申請 | `siteId`・`name`・`platform`・`version`・`scope` (`connect` だけ)・`pollChallenge`・`claimChallenge` | 201 `join`・`state`・`code`・`approveAt`・`expiresAt`・`askEverySeconds` |
| 様子 | `join`・`pollKey` (・`withdraw`: `yes`) | 200 `join`・`state`・`expiresAt`・`askEverySeconds` |
| 受け取り | `join`・`claimKey`・`claimId` | 200 `siteId`・`scope`・`token`・`connectBy` |

誤りは `{"error": 語}`。400 形が違う、403 受けない要求、404 `unknown_join` (番号が無いのも鍵が違うのも同じ)、409 `not_approved`・`site_taken`、410 もう受け取れない、429 `retry-after` だけ待つ。答えは全部 `cache-control: no-store`。

## 3. 状態 {#SPEC-CC-FEDERATION-JOIN-BOOK}

```
pending ─認める─▶ approved ─受け取る─▶ claimed ─つながる─▶ (使っている)
   │ 断る          │ 取り消す             │ 10 分つながらない ─▶ unused
   │ やめる        │ 10 分受け取らない     │ 同じ拠点の新しい受け取り ─▶ replaced
   │ 60 分         ▼                      │ 人が取り消す ─▶ revoked
   ▼               revoked・expired
denied・cancelled・expired
```

- 申請しただけでは、`federation_sites` に何も書かない。資格は、受け取りと同じ transaction で作る。受け取りが重なっても 1 つしか出ない。
- 同じ 2 つの鍵の申請がもう 1 度来たら、前の申請を返す (答えが届かなかった送り直し)。
- 同じ `claimId` の受け取りがもう 1 度来たら、つながるまでの 2 分だけ、同じ資格を返す。
- 同じ名前の拠点の申請を認めて受け取ると、前の資格はその場で使えなくなり、前の接続も切れる。受け取るまでは、前の接続に触らない。
- 申請と別の方法で登録した拠点の名前は、申請では使えない (`site_taken`)。
- 終わった申請は 90 日で消す。
- 切れた後のつなぎ直しは、同じ資格で行う。申請はやり直さない。資格に期限は無く、替える時は新しく申請する。

## 4. 資格と、渡す相手の確かめ {#SPEC-CC-FEDERATION-JOIN-GATE}

1. 申請する側が、2 つの乱数 (`pollKey` と `claimKey`、32 バイト) を作り、その SHA-256 だけを送る。
2. Cc は確認の番号 (`code`) を、申請した側にだけ返す。
3. 人は、申請した側の画面に出た番号を Cc の画面に入れて認める。Cc の画面には番号を出さないので、別の申請を取り違えて認められない。
4. 受け取れるのは、`claimKey` を持つ相手だけ。

DB に残すのは、鍵の SHA-256 と、拠点の台帳にある暗号にした資格だけ。記録・画面・一覧には、鍵・番号・資格を出さない。

### 任せる範囲

申請で渡す資格の範囲は `connect` だけで、つないで空きを申告する事しかできない。作業の枠 (`tasks`)、会話の枠 (`sessions`)、`/v1/nexus/…` の報告 (`reports`)、ワーカーの中継は、範囲に無ければ受けない。空きがあると申告されても、作業は 1 件も配らない。

**後から作業を渡せるようにする時**は、`federation_sites.scope` に `tasks` を足す。つなぎ方・資格・枠は変わらず、つなぎ直しも要らない。範囲を広げるのは、申請ではなく人が決める事にする (その画面は、まだ作っていない)。作業を載せる側は、`SitesRepo::allows(site, "tasks")` が真の拠点を、ほかの拠点と同じ台帳 (`TaskLedger`) で扱えばよい。

## 5. 認める画面 {#SPEC-CC-FEDERATION-JOIN-SCREENS}

`/joins` に、申請 (拠点の名前・OS・版・頼んでいる範囲・期限)、つながっているか、空き、初めてつながった時刻、だれが認めたかを出す。同じ名前の拠点が既につながっている時は、替わる事を書く。

| 道 | 役目 |
|---|---|
| `GET /joins`、`GET /v1/admin/federation-joins` | 見る。管理者か、公開側でない loopback |
| `POST /v1/admin/federation-joins/:id/approve` (`code`) | 認める |
| `POST …/:id/deny`、`…/:id/revoke` | 断る、取り消す |

書けるのは、公開ホストで Cernere にログインした owner / admin が、同じオリジンの画面から押した時だけ。管理トークン・クライアントの鍵・Cc の AI からは書けない。さらに、

- **[自動接続](cernere-link.md)の Cc では、最初に Cc を Cernere につないだ本人だけ。** 別の管理者は、確認の番号が合っていても 403 `owner_only` で断られ、画面には操作のボタンが出ない (見ることはできる)。本人が決まっていなければ、だれもできない。自動接続のログインには組織の情報が無いので、`CONCORDIA_FEDERATION_ENTRANCE_ORG` は書かない。
- 資格情報を手で書いた Cc では、`CONCORDIA_FEDERATION_ENTRANCE_ORG` を書けば、その組織の人だけになる。

管理トークンを持つ、その機械の管理者は、今までどおり `POST /v1/federation/sites/:id/revoke` で拠点を失効できる (認める事はできない)。

## 6. 本番で認可するのに要る物

1. 管制の Cc に、画面の公開ホスト (`CONCORDIA_WEB_PUBLIC_HOST`) と `CERNERE_URL` があること。欠ければ、申請の口を開けようとしても起動しない。`CONCORDIA_CERNERE_*` を書かなければ [自動接続](cernere-link.md) になり、2 つの口は、管理者の最初のログインでつながった時に開く。
2. 資格情報を手で書くなら、その Cernere に、Cc の project と、認める人の組織 (owner か admin) があること。自動接続なら、認める本人が最初にログインしてつなぐこと。
3. 画面の公開ホストの側は、今のログインの道 ([web-sso](web-sso.md)) を通ること。申請の名前は、画面の名前と別にする。同じ名前を書くと起動しない。

## 7. 設定

| 環境変数 | 意味 |
|---|---|
| `CONCORDIA_FEDERATION_ENTRANCE_URL` | 拠点がつなぐ公開の URL (`https://名前`) |
| `CONCORDIA_FEDERATION_ENTRANCE_PORT` | 申請の口の番号 |
| `CONCORDIA_FEDERATION_ENTRANCE_WS_PORT` | 接続の口の番号 |
| `CONCORDIA_FEDERATION_ENTRANCE_ORG` | 任意。認めてよい人の組織の ID |

上の 3 つがそろった時だけ開く。1 つも無ければ、今までと何も変わらない。ほかに `CONCORDIA_FEDERATION_LISTEN=1`・`CONCORDIA_DB_PATH`・第 6 章の 1 が要る。`CONCORDIA_FEDERATION_ALLOW_ANY_REMOTE` は要らない。

**前の版に戻す時**は、先に `/joins` で申請から入った拠点を全部取り消す。前の版は `scope` を読まないため。

## 8. 試験

- 単体と、127.0.0.1 の本物の HTTP・WebSocket: `native/tests/federation_join/`
- 通し: `native/tests/e2e/federation_join.mjs`。本物の Cc と nexus-runner を、TLS の入り口 (トンネルのふり) でつなぐ。手で動かす。
- 本物の Cloudflare・AWS・dots を通す確かめは、まだしていない。

### 自動接続した組織の本人向け表示（UX-CC-W1、SPEC-CC-FEDERATION-JOIN-SCREENS）

管理者が Cc 本体の保護された設定で明示したときだけ、連携した本人が `GET /joins` で有効な接続申請を確認できる。
組織モード、既存の申請用待受、Cr の既存本人登録が前提。専用サイトや OAuth クライアントの登録は不要。

- 追加設定 `CONCORDIA_CERNERE_JOIN_VIEW` は既存の有効な `CONCORDIA_CERNERE_SCREEN_APPROVAL` と同じ issuer、host、userId、tenantKind（organization）、tenantId、scope、expiresAt の 7 項目。scope の値だけを `cc:screen:joins` とし、expiresAt は既存許可と同じか短い将来の UNIX 秒とする。既存許可は変更しない。対象者・組織を別の入力から推定しない。
- Cr の同じ接続で本人、所属、管理者・組織所有者、失効、期限を検証し、既存の連携者と照合する。組織の制限が指定されている場合も維持する。追加設定が無い場合や一致しない場合は従来通り拒否する。失効時は更新しても申請を返さない。
- HTML に接続のみの申請の拠点名、表示名、OS、版、期限、入れ替えの有無を出す。確認番号、申請 ID、承認者、資格、履歴を含めない。申請と接続の台帳は変更しない。従来の人間向け承認画面とサーバーの確認番号判定は維持する。
- この閲覧を管理セッションに読み替えない。管理 API や更新は引き続き不可。本人照会のみの Cr では [別の業務認可](cc-business-grant.md) による申請ごとの本人再確認が必要であり、この表示設定だけでは承認できない。Sites や AI が代理で受理しない。
- 検証は CTest の `concordia.federation_join.owner`。検証組織の本人が対象ホストの `/joins` を開き、依頼元で表示された拠点・時刻・権限と突き合わせる。期限を過ぎたときは依頼元で再申請する。表示を停止する場合は追加の閲覧許可だけを外す。

### 一件ずつの本人承認（CC-AUTH-01）

上記の閲覧許可とは別に、管理者が保護設定 `CONCORDIA_CERNERE_JOIN_STEP_UP=cc:join:approve` を指定し、Cr が[同じ接続での個別確認](cernere-link.md#申請を一件だけ認める接続契約cc-auth-01)に対応したときだけ使う。既存のサイト権限、接続先、登録、キーを変更しない。設定を外すと閲覧専用に戻る。

1. Cc 本体の `/joins` を開き、保留中の申請 ID、拠点、期限、接続のみであること、同名拠点の入れ替え表示を確認する。入力する確認番号は申請元の画面だけで入手する。
2. 「本人確認を準備」で同一 Origin の `POST /joins` に action=begin と id を送る。表示されたリンクから Cr を開き、本人が対象を照合し、パスキーで承認する。ここまででは Cc の申請は保留中。
3. 元のタブで確認番号を入力し「この接続だけを承認」を押す。同じ POST に action=approve、id、approvalId、code を送る。Cr の一回消費と現在の本人照合を通り、確認番号・対象・権限・期限が一致するときだけ、既存のトランザクションで保留中から承認済みに移す。資格の受け取りは従来の申請元だけ。拒否・失効・再使用・結果不明・通信障害では自動承認も自動再試行もしない。画面を更新し、保留中なら本人確認からやり直す。

どちらの POST も人間用ホスト、既存の本人 Cookie と同一 Origin、Fetch Metadata、application/json を要求する。資格の発行、変更、取消、タスク委託や他の管理操作をこの画面には追加しない。申請番号は画面と本文のみに置き、確認番号やセッション情報を URL、ログ、永続ブラウザー保存に出さない。
