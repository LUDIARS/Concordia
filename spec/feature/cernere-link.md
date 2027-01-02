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
Cernere に Concordia を登録して鍵を書き写す手順をなくす。管理者が Concordia を開き、Cernere でログインすれば、登録も鍵の受け取りも済む。

## 1. ログインする人から見た流れ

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
| CC-LINK-INV-07 | 最初につないだ人を、この Concordia の本人として覚える。別の管理者がログインしても、つなぎ直しても変わらない。だれがつないだか分からないまま、つながった状態を残さない |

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

- 利用者の番号は Cernere ごとの物なので、`CERNERE_URL` を別の Cernere に変えてつなぎ直せば、その時の人になる。
- 同じ Cernere のまま本人を替える画面は無い。Concordia を止め、DB の表 `cernere_link` の行を消して起動し、新しい本人が最初にログインする (Cernere に登録が残っているので、パスキーを確かめてつなぎ直す)。

## 5. 設定

| 設定 | 意味 |
|---|---|
| `CONCORDIA_WEB_PUBLIC_HOST` | 公開ホスト名。Cernere と同じ親ドメインの下にする |
| `CERNERE_URL` | Cernere の URL。同じ PC なら `http://127.0.0.1:<port>`、ほかは https だけ |
| `CONCORDIA_DB_PATH` | 鍵を置く DB |
| `CONCORDIA_SECRET_KEY` | 暗号化の鍵。`CONCORDIA_LOCAL_SECRETS_DIR` を使えば、最初の起動で自分で作る |

`CONCORDIA_CERNERE_PROJECT_KEY`・`_CLIENT_ID`・`_CLIENT_SECRET` は書かない。足りなければ起動しない (終了コード 2)。
つながれば、起動し直さずに、画面とほかの待ち受けが開く。サービス間の通信 (`CONCORDIA_SERVICE_LINK=1`) だけは、今までどおり資格情報を手で置く。

## 6. 試験

- `native/tests/web_sso_link_test.cpp`: 控え、入口、鍵の置き場所、つなぎ直し、本人、回数。
- `native/tests/e2e/cernere_link.mjs`: 本物の Concordia と Cernere (C++ 版) を別のプロセスで動かし、最初のログイン、本人だけの操作、つなぎ直しまでを通す。手で動かす。

まだしていない事: 実際のブラウザと、トンネルの後ろでの確かめ。
