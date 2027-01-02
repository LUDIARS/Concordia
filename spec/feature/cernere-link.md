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

以下は従来の管理セッションでの流れ。Cr が `operator:identity` の本人証明を返す版では、Cc の管理権限を別途確認する必要がある。この変更では本人証明だけによる画面の利用を 503 で止め、管理者 Cookie を発行しない。初回の引き換えが Cr で確定済みの可能性がある場合は、`cernere_pending` を保持し、再起動後も再試行しない。運用者が Cr と Cc の確定状態を照合する。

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

## 6. 試験

- `native/tests/web_sso_link_test.cpp`: 控え、入口、鍵の置き場所、つなぎ直し、本人、回数。
- `native/tests/e2e/cernere_link.mjs`: 本物の Concordia と Cernere (C++ 版) を別のプロセスで動かし、最初のログイン、本人だけの操作、つなぎ直しまでを通す。従来の管理セッションを前提とした手動シナリオで、本人確認専用の Cr には対応していない。

まだしていない事: 実際のブラウザと、トンネルの後ろでの確かめ。
