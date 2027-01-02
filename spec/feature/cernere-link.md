---
id: CC-CERNERE-LINK
title: Cernere への自動接続 (C++ 版)
type: feature
service: concordia
domain: web-access
status: implemented
---

# Cernere への自動接続 (C++ 版)

> 所属ドメイン: [`web-access`](../domains/web-access.domain.json)。資格情報を手で置く形は [web-sso](web-sso.md)。Cernere の側の約束は、Cernere の `spec/interface/service-connect.md`

もとの決定は 2027-01-01 の「CcとCrの接続はCcにログインする際に勝手に行われるようにして」。
Cernere に Concordia を登録して鍵を書き写す手順をなくす。指定した管理者が Concordia を開き、Cernere でログインすれば、登録も鍵の受け取りも済む。

## 1. ログインする人から見た流れ

以下は従来の管理セッションでの流れ。Cr が `operator:identity` の本人証明を返す版では、Cc の管理権限を別途確認する必要がある。本人証明しかない場合は 503 で保留し、管理者 Cookie を発行しない。所有者専用の画面表示は第 5 章の限定許可を参照。初回の引き換えが Cr で確定済みの可能性がある場合は、`cernere_pending` を保持し、再起動後も再試行しない。運用者が Cr と Cc の確定状態を照合する。

| いつ | する事 |
|---|---|
| 最初の 1 回 | Concordia を開く → Cernere のパスキーでログイン → 名前を見て「つなぐ」を押す → Concordia の画面が開く |
| 2 回目から | Concordia を開く → (Cernere にログインしていなければ、パスキー) → 画面が開く。押すものは無い |
| 鍵をなくした・登録を止めたあと | 最初と同じ。登録が生きていれば「つなぎ直す」で、パスキーをもう一度確かめる |

入れるのは Cernere の管理者だけ。登録が無い間に管理者でない人が来ても、何も登録されない。

## 2. 不変条件

| ID | 守る事 |
|---|---|
| CC-LINK-INV-01 | つながるまで、公開側の要求にはログインの 2 つの口だけが答える。ほかは、署名や専用の鍵の口も含めて 401。個人の画面・ワーカー・連合・拠点からの申請の待ち受けも開かない |
| CC-LINK-INV-02 | ログインを終えられるのは、始めたブラウザだけ。控え (state と PKCE の元の値) は、暗号化した Cookie に 10 分だけ置く。合わなければ、番号を Cernere へ出さない |
| CC-LINK-INV-03 | 鍵は Cernere との直接の通信でだけ受け取り、DB に暗号化して置く。ブラウザ・アドレス・記録には出さない |
| CC-LINK-INV-04 | 公開側の要求は、毎回 Cernere に確かめてから通す。届かなければ 503 で断る (手元の判定へ戻さない) |
| CC-LINK-INV-05 | Cernere が資格情報を断ったら、つながっていない状態に戻る。勝手に登録し直さない |
| CC-LINK-INV-06 | 資格情報を 1 つでも手で書いてあれば、この仕組みは動かない ([web-sso](web-sso.md) のまま) |
| CC-LINK-INV-07 | 運用者が指定し、Cernere のログインで確かめた人だけを、この Concordia の本人として覚える。別の管理者がログインしても、つなぎ直しても変わらない。だれがつないだか分からないまま、つながった状態を残さない |

loopback と Tailscale の入口は、どちらの形でも変わらない。

## 3. 口

| 口 | 答え |
|---|---|
| `GET /auth/cernere/login?to=<Cc の中の場所>` | Cernere の画面へ 303。場所が Cc の外なら `/` にする |
| `GET /auth/cernere/callback` | 番号を使い切って、`to` へ 303。だめなら理由の画面 |

- 人がページを開いた要求だけをログインへ送る。画面の中の取得・枠の中・WebSocket・POST は 401。
- 同じ相手は 1 分に 30 回、全体で 300 回まで。入った直後 (15 秒) にまたログインへ戻されたら、回り続けずに止まる。
- Cookie は `__Host-cc-login` (控え)、`__Host-cc-sso` (Cernere のセッション、12 時間)、`__Host-cc-entered` (入った直後の印)。

## 4. 鍵

- 表は `cernere_link` の 1 行。Cernere の URL と公開ホストも持ち、どちらかが変われば使わない。秘密は `CONCORDIA_SECRET_KEY` で暗号化する。
- 鍵をなくして開けなければ、つながっていないのと同じ。次のログインで、同じ登録の鍵を作り直す (登録は増えない)。
- Cernere で登録を止めると、長くて 1 分ほどで入れなくなる。

### 本人

同じ行に、最初につないだ Cernere の利用者の番号 (`linked_by`) を置く。拠点からの接続の申請を認める・断る・取り消すのは、この人だけ ([federation-join](federation-join.md) 第 5 章)。ほかの画面は、今までどおり Cernere の管理者なら使える。

- CC-LINK-INV-08: Cr 側は保護された設定 `CERNERE_CONNECT_CONCORDIA_PIN` を照合する。JSON は `issuer`（Cr の発行者と一致する HTTPS Origin）、`userId`（本人 UUID）、`host`（許可済みの Cc 公開ホスト名）、`tenantKind`（personal または organization）、`tenantId`（個人なら userId と同じ値、組織なら組織 UUID）の 5 項目。UUID は小文字とする。
- Cc 側は運用者が保護された設定で指定した CONCORDIA_CERNERE_OWNER_ID と operator.login の userId が一致する場合にだけ、同一トランザクション内で既存行を照合して保存する。既存行の Cr URL、公開ホスト、本人は変更しない。
- 従来の管理セッションでは Cc の本人指定が未設定でも登録済みの本人がいる同じ接続では他の有効な管理者も通常ログインできる。新規登録と再接続は、本人の指定がない限り拒否する。
- Cr を先に更新する。設定と既存の本人が一致することを変更前に確かめ、不明・不一致なら作業を止める。復旧時は同じ接続先と本人指定に戻し、稼働中の行や鍵は削除しない。

## 5. 設定

| 設定 | 意味 |
|---|---|
| `CONCORDIA_WEB_PUBLIC_HOST` | 公開ホスト名。Cernere と同じ親ドメインの下にする |
| `CERNERE_URL` | Cernere の URL。同じ PC なら `http://127.0.0.1:<port>`、ほかは https だけ |
| `CONCORDIA_CERNERE_OWNER_ID` | Cr 管理者の確定済み UUID (小文字)。利用者の入力やメールから決めない |
| `CONCORDIA_DB_PATH` | 鍵を置く DB |
| `CONCORDIA_SECRET_KEY` | 暗号化の鍵。`CONCORDIA_LOCAL_SECRETS_DIR` を使えば、最初の起動で自分で作る |

`CONCORDIA_CERNERE_PROJECT_KEY`・`_CLIENT_ID`・`_CLIENT_SECRET` は書かない。足りなければ起動しない (終了コード 2)。
つながれば、起動し直さずに、画面とほかの待ち受けが開く。サービス間の通信 (`CONCORDIA_SERVICE_LINK=1`) だけは、今までどおり資格情報を手で置く。

### 所有者の画面だけを開く場合

運用者は所有者の確認後に、保護された Cc 設定に `CONCORDIA_CERNERE_SCREEN_APPROVAL` を登録する。既定は未設定。値は Cr の PIN と同じ 5 項目に `scope`（厳密に `cc:screen:fronts`）、`expiresAt`（将来の UNIX 秒）の 2 項目を加えた JSON。利用者の要求から作らない。本人 UUID は `CONCORDIA_CERNERE_OWNER_ID` とも一致させる。期限切れ設定での起動は拒否する。稼働中に期限を過ぎると画面を開けない。

- 既存の画面用ホスト、DB、鍵と `CONCORDIA_FRONT_URL` の構成を先に確認する。登録先の Cr が返すログイン先の Origin は指定 issuer と一致する必要がある。Cr の `operator.login` と `operator.verify` を専用の同一接続で行い、現在の所有者・登録先・所属・認証世代と期限を確認する。組織では owner のみ。引換後に結果が不明なら自動再登録しない。
- Cookie は Cc 内でのみ対応付けられる参照。再ログインで旧参照を失効させる。Cr 資格をブラウザへ渡さない。公開側では `GET /` から `GET /fronts` へ送り、この HTML だけを許可する。画面は管理データの読み取り権限が未付与であることを表示する。管理 API・登録一覧・書き込み・Nexus 承認・Sites の認可操作はこの参照では使えない。
- 本人による正式な初回連携が成立すると、従来どおり既に構成された専用の待受が起動する。画面の許可から連合や Sites の資格は発行しない。公開経路と人間の承認は別途必要。

## 6. 試験

- `native/tests/web_sso_link_test.cpp`: 控え、入口、鍵の置き場所、つなぎ直し、本人、回数。
- `native/tests/e2e/cernere_link.mjs`: 本物の Concordia と Cernere (C++ 版) を別のプロセスで動かし、最初のログイン、本人だけの操作、つなぎ直しまでを通す。従来の管理セッション向け。本人確認専用の Cr では `--owner-page` を追加し、限定表示、管理 API 拒否、申請用と WSS 用の待受、別ログインと Cr 停止時の拒否を確認する。

まだしていない事: 実際のブラウザと、トンネルの後ろでの確かめ。

### 申請を一件だけ認める接続契約（CC-AUTH-01）

[申請の本人確認](federation-join.md)に使う Cr との相互運用候補。両側の固定版による通し試験が完了するまで有効にしない。`operator:identity` は従来通り本人照会に限定する。操作対象は `joins.approve` の一件だけ。

- [Cr の接続仕様](https://github.com/LUDIARS/Cernere/blob/9c5c10035c929e8b571edab3cdaea00d157d19ac/spec/interface/service-connect.md#L166) の operator 専用 /ws/project 接続を維持する。join_begin の要求は operatorToken と requestId（Cc の不変の申請 ID）。応答の approvalId は小文字 16 進 64 文字、approvalUrl は固定した issuer に /connect/join?approvalId= と照合番号を連結した URL に限る。expiresAt は最長 300 秒後の UNIX 秒。
- 本人は Cr の画面で対象を照合して申請ごとのパスキー確認を行う。照合番号だけでは申請を承認できない。Cc の確認番号は Cr に送らず、operatorToken はブラウザーへ渡さない。
- 同じ接続の join_consume は operatorToken、requestId、approvalId の 3 項目。Cr が承認を一度だけ消費したときの approved=true、issuer、projectKey、userId、tenantKind=organization、tenantId、aud=cc、scope=cc:join:approve、requestId、expiresAt を照合する。待機中の approved=false は承認として扱わない。
- 承認後は最大 60 秒で元の認証と画面の期限内。同じ接続で operator.verify を再照合し、世代・所属と本人の状態を確かめる。失効・切断・結果不明は承認しない。Cc では永続台帳の同じ申請 ID について、期限内かつ未処理の行だけを原子的に更新する。
