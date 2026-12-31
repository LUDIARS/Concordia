---
id: CC-WORKER-GATE
title: ワーカーが公開の 443 から管制へつなぐ道 (C++ 版)
type: feature
service: concordia
domain: worker-gate
status: draft
---

# ワーカーが公開の 443 から管制へつなぐ道 (C++ 版)

> 所属ドメイン: [`worker-gate`](../domains/worker-gate.domain.json)。ワーカーの側は [ワーカー](execution-worker.md)、頼みの中身は [取り次ぎ](session-run-relay.md)、正本の台帳は [台帳](session-runs.md)

もとの決定は 2026-12-30 の「公開の 443 が先」「AWSでWSSでつなぐよ」「入り口は CloudFront」と、「CcとCrがサービスで接続する / CrでログインしてCc管制に接続する / 管制CcからワーカーCcトークンの発行する / ワーカーCcにSecretでトークンわたしてWSS接続する」(Cr = Cernere)。
Tailscale の中の道 ([取り次ぎ](session-run-relay.md)) は残す。替わるのは運び方と名乗り方だけで、割当・ACK・控え・二重起動を防ぐ所は同じ物を使う。

## 1. 形

```
管理者 ── Cernere でログイン ──▶ 管制の画面 ── トークンを出す・取り消す
                                     │ 値は 1 度だけ。管制にはハッシュだけが残る
                                     ▼ 人が、その環境の秘密の置き場に入れる
[各環境] Nexus・ランナー ─(同じ PC の中の口)─ concordia-worker
                                                │ 外向きだけ。WSS 443、切れたら短い HTTPS。トークンは見出しで送る
                                                ▼
                                入り口 (TLS が終わる。種類は問わない)
                                                ▼
                              管制の専用の口 (127.0.0.1) ── 台帳
```

- 管制と Cernere は、サービスどうしでつなぐ ([web-sso](web-sso.md) の project の資格)。人のログインを確かめるためだけに使い、ワーカーの要求では Cernere に聞かない。つなぐ相手は C++ 版の Cernere だけ (2026-12-30「CrはNodeを使わない」)。
- 専用の口は、画面・管理・連合とは別の port で、loopback だけで待つ。道は `POST /worker/call` と `GET /worker/ws` の 2 つ。ほかは 404。

## 2. 要求と答え (契約 `cc-worker-gate/2`)

見出しは `authorization: Bearer <トークン>` と `x-concordia-worker: <自分の名前>`。WSS では開く要求だけ、短い HTTPS では毎回付ける。

| 要求 | 意味 |
|---|---|
| `v` | 2 |
| `id` | 要求の番号。答えと合わせるため |
| `call` | `hello`・`launcher`・`attempt`・`state`・`harness`・`think`・`loop` |
| `params` | 取り次ぎの中身 |
| `known` | 予約の問い合わせで、持っている答えの SHA-256。同じなら 304 で中身を返さない |

答えは `v`・`id`・`worker` と、`status`+`body` (台帳の答え) か `refused` (断った理由)。
この形でない答え (間の入り口のエラーなど) は、「届いたか分からない」と数える。断られたとは数えない。
同じ要求が 2 度届いても困らないのは、台帳の番号と 1 回限りの鍵による。運び方では防がない。

## 3. トークン

正本は管制の表 `worker_tokens`。

| 持つ物 | |
|---|---|
| ワーカーの名前 | `concordia_worker_` で始まる小文字の英数字と下線、50 文字まで |
| 任せる拠点 | 登録のある拠点だけ。1 つの拠点を 2 台に任せない |
| 考える仕事も任せるか | 出す時に選ぶ。既定は任せない。入れ替えても変わらない |
| 審査の頼みも任せるか | 出す時に選ぶ。既定は任せない。入れ替えても変わらない ([審査の取り次ぎ](review-relay.md)) |
| オートループを任せる拠点 | 出す時に、任せる拠点の中から 1 つ選ぶ。既定は無し。入れ替えても変わらない (第 10 章) |
| 出した人・終わらせた人 | Cernere の利用者の番号 |
| 期限 | 1〜365 日。画面の初めの値は 90 日 |
| 最後に使った時刻 | 1 分ごとの細かさ |
| 値 | SHA-256 だけ。値は `ccw_` + 乱数 32 バイト |

| ID | 守ること |
|---|---|
| CC-GATE-INV-01 | 出す・入れ替える・取り消すは、Cernere でログインした組織の owner・admin が、同じオリジンの画面から送った時だけ。管理トークン・loopback・道具の鍵・AI では通さない |
| CC-GATE-INV-02 | 値は、出した時の答えに 1 度だけ入る。一覧・記録・DB・URL・引数には出さない |
| CC-GATE-INV-03 | 使えるトークンは 1 台に 1 つ。入れ替えの間だけ、前の物が 1 時間残る |
| CC-GATE-INV-04 | 取り消すと、その場で開いている接続を切り、次の要求から断る。期限が来た物は、次の要求で切る |

口は `/v1/admin/worker-tokens` (`http/worker_token_routes.hpp`)、画面は「ワーカー」(`/workers`)。

**ある人が出した物を全部取り消す** 操作もある (`revoke-issued-by`)。組織から外れた人の分を、その日に終わらせるため。入れ替えた物は、入れ替えた人が出した物と数える。Cernere で人を外しただけでは、その人が出したトークンは止まらない。

**端末から頼む時** は `concordia-cli worker-token issue|rotate|revoke`。端末には合言葉と、受け取りの鍵 (端末だけが持つ) が渡る。
管理者が画面に合言葉を打ち、中身を見て許すと、頼んだ端末だけに値が 1 度出る。許した画面には出ない。許すまで何も変わらず、10 分で消える。

ワーカーは値を `CONCORDIA_WORKER_TOKEN` で受ける。Excubitor の Vault から渡せる。読んだら環境から消す。入れ替えは、値を替えて起動し直す。預かった結果の控えはそのまま使える。

## 4. 確かめる順と断り方

| 順 | 見る物 | 断り |
|---|---|---|
| 1 | `Origin` が無い、`Host` が決めた名前 | 403 |
| 2 | 道と方法、大きさ (1 MiB まで) | 404・405 |
| 3 | トークンが使える | 401。違う・期限切れ・取り消しのどれかは書かない |
| 4 | 名乗った名前が、トークンの持ち主と同じ | 403 `wrong_worker`。別の機械のトークンを置いた取り違え |
| 5 | 1 台で続けて 60 回、ならして 1 秒に 20 回まで | `refused: busy` と待つ時間 |
| 6 | 要求の形 | `refused: bad_request` |
| 7 | 任せた拠点、台帳の決まり | 台帳の答えのまま |

記録には、名前と接続の始まりだけを書く。本文・トークン・資格は書かない。

## 5. Cernere が止まった時

トークンは管制が自分で確かめるので、つながっているワーカーは切れない。新しい仕事も始まり、管制が起動し直しても続く。
止まるのは人の操作だけで、ログイン・発行・取り消しは 503 になる。Cernere が止まっている間に急いで切りたい時は、入り口を閉じる。

出した人が組織から外れても、その人が出したトークンは自動では止まらない。

## 6. ワーカーの側の動き

| | |
|---|---|
| ふだん | WSS 1 本。25 秒ごとに生きているかを確かめる |
| 切れた時・通らない時 | `POST /worker/call` に替え、WSS を開き直し続ける。間は倍々で 60 秒まで |
| 仕事の有無の問い合わせ (WSS が無い間) | 動きがある間は 5 秒、無い間は 30 秒。WSS が通らないまま 1 台が動き続けても、月に約 60 万回。失敗は倍々で 60 秒まで。前後 10% ずらす |
| `Retry-After` | その間は何も送らない (60 秒まで) |
| 同じ機械の 2 本目の接続 | 新しい方を残す |

送り直しはしない。

## 7. 設定

管制は、次の 2 つがそろった時だけ開く。`CONCORDIA_SESSION_RUNS=1`・`CONCORDIA_FEDERATION_LISTEN=1` も要る。トークンを出すには、画面の Cernere のログイン ([web-sso](web-sso.md)) も要る。

| env | 意味 |
|---|---|
| `CONCORDIA_WORKER_GATE_URL` | ワーカーがつなぐ公開の URL (`https://名前`)。この名前の要求だけを受ける |
| `CONCORDIA_WORKER_GATE_PORT` | 127.0.0.1 で待つ port。入り口だけがここへ渡す |

ワーカーは `CONCORDIA_WORKER_NAME`・`CONCORDIA_WORKER_CONTROL_URL` (管制の `CONCORDIA_WORKER_GATE_URL` と同じ `https://…`)・`CONCORDIA_WORKER_TOKEN`。
`concordia-worker check` で、つながるかと WebSocket が通るかを確かめる。

## 8. 確かめた範囲

- `native/tests/worker_gate/gate_test.cpp`: 本物の口とワーカーの道を 127.0.0.1 でつなぐ
- `native/tests/e2e/session_run_loop.mjs --route gate`・`gate-short`: 本物の実行ファイルと、TLS を終わらせる偽の入り口。発行・取り違え・取り消し・入れ替え・端末からの頼み・Cernere の停止・WSS だけの切断を含む
- 同じ通しに `--cernere-build <フォルダ>` を渡すと、本物の Cernere (C++ 版) と使い捨ての Postgres・Redis で動く。作り物の利用者が、ソフトウェアのパスキーで Cernere に入り、OIDC を通って管制にログインする。Cloudflare Access の署名だけが偽物
- `--nginx <nginx>` を渡すと、本物の nginx と第 9 章のひな形を間に置く

本物の入り口 (CloudFront・Cloudflare Access)、Windows、別の PC の間では、まだ確かめていない。

## 9. 入り口

入り口に要ることは次のとおり。種類は問わない。

- TLS を終わらせ、`Host` を公開の名前のまま、見出し `authorization`・`x-concordia-worker` と WebSocket の見出しを落とさずに渡す
- `/worker/call` と `/worker/ws` だけを渡す。画面・管理・連合の口は渡さない
- 答えを溜めない・書き換えない。本文 (1 MiB まで) と見出しを記録しない
- 15 秒までの答えを待つ。WebSocket は 25 秒ごとの確かめで保つ

CloudFront を前に置くときは、同じ機械の nginx で TLS を受ける。設定のひな形は `native/deploy/worker-entrance.conf.in`。CloudFront が付ける合言葉の見出しが無い要求を、管制に渡す前に断る。

## 10. オートループの頼み (`loop`)

コードの側の名前は `SPEC-CC-WORKER-GATE-LOOP`。

各自の Nexus が回すオートループ ([auto-loop-cc.md](auto-loop-cc.md)) の届け出を、ワーカーが運ぶ。契約は `cc-loop/1`、本文は `{"contract":"cc-loop/1","op":…,"params":…}` の 3 つだけ (256 KiB まで)。
中身と答えは、拠点のトークンで名乗る口と同じ。別の判断は足さない。

| `op` | `params` | 同じ中身の口 |
|---|---|---|
| `status`・`claim`・`results` | その口の本文 | `POST /v1/nexus/loop`・`…/claims`・`…/results` |
| `settings` | その口の本文 | `POST /v1/nexus/settings` |
| `cards` | その口の本文 | `POST /v1/nexus/cards` |
| `answers` | 読まない | `GET /v1/nexus/answers` |
| `ack` | その口の本文 | `POST /v1/nexus/answers/ack` |

- **だれの Nexus かは、接続の身元で決める。** トークンの「オートループを任せる拠点」が、その拠点になる。本文に拠点の欄は無く、書けば 400
- 拠点の持ち主は `CONCORDIA_NEXUS_OWNERS`。設定を認める・カードに答えるのは、その人だけ (道が替わっても同じ)

| 答え | 意味 |
|---|---|
| 403 `loop_not_allowed` | トークンが、オートループを任せていない (既定) |
| 403 `site_not_active` | 任せた拠点の登録が無い |
| 503 `loop_not_open` | 管制がまだつないでいない。Tailscale の道はいつもこれ |
| 503 `nexus_loop_disabled` | 旗 `CONCORDIA_NEXUS_LOOP` が切。`settings` と `cards` も含めて、どの `op` も同じ |
| 404 `not_found` | 知らない `op` |

ワーカーは中を読まず、控えず、送り直さない。送り直しは Nexus が同じ番号でする。

## 管制の固有URL（追加提案、旧口の移行期間）

登録名をIDとして POST `/worker/{worker}/call` と GET `/worker/{worker}/ws` を追加する。既存の一意な登録名・トークン表・期限・回転・失効・サイト制約を使う。新しい子は固有URLを使い、親を先に更新する。親はパス、x-concordia-worker、Bearerの所有者の一致を要求する。旧口も認証は必須。TLSを入口で終端し、平文の区間は専用loopbackだけ。別親への権限は付与しない。

既存の人向け管理口と承認手続きは変更しない。Cr停止中にも専用の管理用接続を初期化できるよう、親が明示的に CONCORDIA_LOCAL_WORKER_ENROLLMENT=1 を指定した時のみ、親機のloopbackから POST `/v1/admin/worker-tokens/control/issue` を追加する。転送・ブラウザ・混在資格は不可。既存の管理ヘッダーを要求し、登録済み1拠点・1日分のみ、思考と自動ループ権限なし。親がランダムな登録名とBearerを作り、名前の接頭辞を分ける。rotate/revokeは同じ管理口でこの方式の登録だけを対象とする。管理トークンを子へ渡さない。サービス実行時のCr認可は独立に維持する。

管理CLI相当の直接HTTPで issue は `{"site":"登録済み拠点名"}`、同じ control 配下の rotate と revoke は `{"worker":"発行された登録名"}` をPOSTする。issue と rotate の応答は worker, token, expiresAt を含むので保管・ログ出力しない。失効時には新旧両方を止める。子の設定には既存の CONTROL_URL（HTTPSのオリジン）、NAME、TOKEN を CONCORDIA_WORKER_ 接頭辞で渡す。認可済みの親子管理に限り、既存SSO、拠点のトークン、ジョブの交換資格とは別に検証する。

Linuxでの独立検収は、ビルド出力を B として `node native/tests/e2e/worker_control.mjs "$B/concordia" "$B/src/worker/concordia-worker"`。TLS終端、起動役とランナーは試験用。親子は実バイナリ、個別の一時DBを用い、合成1フレームの取得と結果返却、切断、再送、拒否、終了を検査する。本番サービスや外部プロバイダーには接続しない。
