---
type: feature
title: "各自の Nexus の設定を Cc で認める (v1)"
id: CC-NEXUS-SETTINGS
service: concordia
domain: nexus-intake
status: draft
related:
  - ./nexus-cc-intake.md
  - ./auto-loop-cc.md
  - ./cc-web-screens.md
updated: 2026-12-30
---

# 各自の Nexus の設定を Cc で認める (v1)

> 所属ドメイン: [`nexus-intake`](../domains/nexus-intake.domain.json)

各自の Nexus の設定ファイルを**緩める**変更は、その Nexus の持ち主が Cc のカードで認めるまで効かない。**締める**変更は、すぐ効く (計画の決定 90)。

- **認めるのは、ファイルでなく中身。** Nexus は、設定が許している事の全部を送る。Cc は前に認めた分との差を自分で出し、Cc の文で人に見せる。
- **正本は Cc。** Nexus は起動のたびに取り直す。Cc から届くまでは、何も認められていない物として動く。
- **認めるのは持ち主本人だけ。** 管理者は取り消しだけできる。

## 1. 送る口 `POST /v1/nexus/settings`

名乗り方と接続元の決まりは [nexus-cc-intake.md](nexus-cc-intake.md) の第 1 章と同じ。本文は 64KB まで。知らない鍵があれば 400。

```json
{
  "schemaVersion": 1,
  "grants": [
    {"key": "owner_id", "value": "user-1"},
    {"key": "auto_loop.enabled", "value": true},
    {"key": "auto_loop.projects", "value": "Cc"},
    {"key": "auto_loop.limit", "value": 3},
    {"key": "models.candidates", "value": {"provider": "claude", "modelId": "<モデル ID>", "sortOrder": 0}}
  ]
}
```

差ではなく、今の設定が許している事の**全部**を並べる。順番は問わない。500 件まで。

| `key` | `value` | 個数 |
|---|---|---|
| `owner_id` | 200 文字までの語 | 1 |
| `auto_loop.enabled`・`auto_loop.stampede`・`curation.scheduled`・`chat.enabled` | `true` だけ。OFF は載せない (`false` は 400) | 各 1 |
| `auto_loop.projects`・`auto_loop.categories` | 200 文字までの 1 行 | 何個でも |
| `auto_loop.limit` | 2〜32 の整数。1 は載せない | 1 |
| `models.candidates` | `provider`・`modelId`・`sortOrder` (−100000〜100000) | 何個でも。同じ候補を 2 度は書けない |
| `models.pins` | `family`・`role`・`modelId` | 何個でも。同じ役を 2 度は書けない |
| `approved_offers` | `site`・`kind`・`name`・`version`・`sha256` | 何個でも |

同じ所を 2 通りに決める一覧は、どちらを認めたのか分からなくなるので 400 で断る。

```json
{
  "ok": true, "revision": 7,
  "approved": [{"key": "owner_id", "value": "user-1"}],
  "request": {"requestId": "<SHA-256>", "state": "waiting", "since": "2026-12-25T14:00:00.000Z"}
}
```

- `approved` は、いま認められている分の全部。Nexus は、ファイルとこの一覧の両方にある物だけを効かせる。
- `revision` は `approved` が変わるたびに 1 増える。取り消しや拠点の登録し直しの後も、小さくならない。
- `request` は待っている変更。無ければ `null`。`state` は `waiting` か `declined` (断ったか、取り消した)。
- 同じ一覧は、何度送っても同じ答えになる。

## 2. 突き合わせ

| 届いた一覧と、認めた分の差 | すること |
|---|---|
| 認めた分にあって、届いた一覧に無い | その場で外す。人には聞かない |
| `auto_loop.limit` | 小さい方にする。大きくする分は待たせる |
| 届いた一覧にあって、認めた分に無い | 待たせて、カードを出す |
| モデル (`models.*`) に、足す物と外す物が混ざる | 認めるまで前の組を残し、認めたときに丸ごと入れ替える。外す物だけなら、その場で外す |

一度締めた物を元に戻すのも、緩める変更として認め直す。

## 3. 人が見て認める

- カードは拠点ごとに 1 枚 (出所は `nexus-settings:<拠点 ID>`、鍵は `requestId`)。中身が変われば、前のカードを閉じて出し直す。
- 画面は、足される物と外れる物を、1 つずつ Cc の文で全部並べる。値は省かない。画面で見えない文字と並びを変える文字は、〈U+202E〉のように番号で出す。
- `requestId` は拠点・`revision`・届いた一覧の全部の SHA-256。見ている間に変わっていれば、押しても 409 `request_changed` になり、新しい中身を返す。
- 認めると、届いた一覧の全部が認めた分になる。一部だけは認められない。減らしたいときは、Nexus の設定ファイルを直す。
- 断ると、一覧が変わるまでカードを出し直さない。気が変われば、設定の画面から同じ物を認められる。
- 期限は無い。取り消すか、締めるまで効く。

| 口 | できる人 |
|---|---|
| `GET /v1/nexus/settings` | 見る人が持ち主の拠点の分。管理者と、公開側でない loopback は全部 |
| `POST /v1/nexus/settings/:site/approve`・`/decline` `{"requestId"}` | その拠点の持ち主 (`CONCORDIA_NEXUS_OWNERS`) が、Cernere の SSO で画面にログインしているときだけ |
| `POST /v1/nexus/settings/:site/revoke` | 上の持ち主か、管理トークン |

- 管理者の印・管理トークン・道具の鍵・画面の会話の AI では認められない (403 `owner_only`)。持ち主の対応が無い拠点は、だれも認められない。
- どれも同じオリジンの画面からだけ受ける (管理トークンの取り消しを除く)。

## 4. 取り消しと、認め直しになるとき

- 取り消すと `approved` は空になる。同じ一覧がまた届いても `declined` のままで、カードは出ない。
- 作業の届け出は、その時から断る。ほかの設定は、Nexus が次に送ったときに止まる。動いている作業は止めない。
- 拠点の登録を消すと、認めた分も届いた一覧も捨てる。登録し直したら、認め直しになる。
- 拠点の持ち主の対応が変わると、前の持ち主が認めた分は起動のときに捨てる。新しい持ち主に聞き直す。
- 控えを今の版で読めないときは、何も認められていない物として扱う。

## 5. オートループとのつながり

作業を取る届け出 (`POST /v1/nexus/loop/claims`) は、`auto_loop.enabled` を持ち主が認めていない拠点には渡さない (`settings_not_approved`)。Nexus の点検とは別に、Cc の側でも確かめる。

応答を受け取れずに送り直した届け出も、取り消した後なら断る。Cc にはその作業が残るので、次の状況に載っていなければ「結果が分からない」になり、人が空ける ([auto-loop-cc.md](auto-loop-cc.md) 第 3 章)。

## 6. 旗

- `CONCORDIA_NEXUS_SETTINGS=1` (既定は切) のときだけ、送る口と選ぶ口を開く。切なら 503 `nexus_settings_disabled`。見る口は切でも答える (`enabled: false`)。
- `CONCORDIA_DB_PATH` が要る (無ければ起動しない)。受けるには連合の口、認めるには Cernere の SSO も要る。
- `CONCORDIA_NEXUS_LOOP=1` には、この旗も要る (無ければ起動しない)。

表は `nexus_settings_grants` (C++ 版だけの表。1 拠点 1 行)。
