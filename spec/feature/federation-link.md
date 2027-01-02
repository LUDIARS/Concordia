---
type: feature
title: "連合リンク基盤 (マルチ拠点 Phase 0+1+2)"
description: "本社 ⇄ 拠点 (site) の WebSocket 連合リンク。別ポートの専用 listener (opt-in)・事前共有トークン認証・切断中 outbox・ハートビート・WebUI 拠点一覧・担当サーバスコープ設定配布。"
service: concordia
domain: federation
tags:
  - federation
  - multi-site
  - websocket
status: implemented
related:
  - ../plan/multi-site-federation.md
  - ../feature/trust-boundaries.md
  - ../interface/service-schema.md
  - ../tasks/2026-07-31-federation-phase2-config.md
updated: 2026-07-31
---

# 連合リンク基盤 (マルチ拠点 Phase 0+1+2)

> 所属ドメイン: [`federation`](../domains/federation.domain.json)

[../plan/multi-site-federation.md](../plan/multi-site-federation.md) の Phase 0
(信頼境界の分離) + Phase 1 (連合リンク基盤) + Phase 2 (設定配布) の実装仕様。

用語: 設計書の「子会社」は実装では **site (拠点)** と呼ぶ。既存の `subsidiary`
(出張所 Bot、`/v1/subsidiaries`) とは別概念で、識別子を共有しない。

## 構成

| 責務 | 実装 |
|---|---|
| wire protocol v1 (hello/welcome/event/ack/error) | `src/federation/protocol.ts` |
| 本社 listener (別ポート・WS 専用・opt-in) | `src/federation/hq-listener.ts` |
| 拠点クライアント (outbound・指数バックオフ) | `src/federation/site-client.ts` |
| ライブ接続レジストリ (WebUI 供給) | `src/federation/hq-connections.ts` |
| 拠点登録簿 (トークン at-rest 暗号化) | `src/db/federation-sites-repo.ts` |
| 切断中キュー (上限 + TTL、最古破棄) | `src/db/federation-outbox-repo.ts` |
| 配布用 設定スナップショット (担当サーバスコープ + allowlist) | `src/federation/config-snapshot.ts` |
| 拠点側 設定キャッシュ (オフライン起動用) | `src/federation/config-cache.ts` |
| ロール配線 (env → repo / listener / client、opt-in 起動) | `src/federation/runtime.ts` |
| 管理 API (loopback /v1 面) | `src/api/federation.ts` |
| WebUI 拠点一覧 | `web/src/pages/Federation.tsx` (`/federation`) |

## 信頼境界 (Phase 0)

- 本社 listener は Cc 本体が起動・終了を所有する。プロセス境界と Discord 連携の現状は
  [複数拠点 Gateway の現状確認](federation-gateway-boundary.md) を参照。
- 連合 listener は `node:http` の専用サーバ + `WebSocketServer` で、既存 `/v1`
  (loopback 信頼境界) とは**別ポート・別 origin**。`isLoopbackHost` の起動時拒否は
  変更していない。
- 既定 OFF。`federation-role-settings.md` の DB → env 解決後に enabled + port
  (明示必須、暗黙の既定 port なし) が揃った場合だけ有効化。port は Excubitor catalog に
  登録してから運用する。
- HTTP リクエストは全て 404 — 連合面で受け付ける操作は protocol.ts のフレームのみで、
  `/v1` への透過転送経路は存在しない。
- 拠点間の通信路は Tailscale (WireGuard で暗号化された tailnet) を正とする (2026-10-06 neco 判断)。
  tailnet 外へ出す場合は TLS を前段のトンネル / 逆プロキシで終端した `wss://` にする。
  判定は `src/federation/transport-policy.ts` (純関数) に集約する。
  - **CC-FED-T1**: 拠点クライアントは平文 `ws://` を loopback / tailnet の IP リテラル
    (100.64.0.0/10、fd7a:115c:a1e0::/48) 宛てだけ許す (`resolveHqEndpoint`)。ホスト名 (MagicDNS を含む) は
    解決先を検証できないので平文では許さない。
  - **CC-FED-T2**: 本社 listener は loopback / tailnet 以外からの接続を hello 前に close 1008 で切る。
    TLS 前段が tailnet 外のアドレスから繋ぐ構成だけ、env `CONCORDIA_FEDERATION_ALLOW_ANY_REMOTE=1` で外せる。
  - **CC-FED-T3**: `PUT /v1/federation/site` は T1 に反する `hq_url` を保存時点で 400 にする
    (起動後に拠点クライアントが例外で黙って止まらない)。
- 拠点 Concordia の拠点設定 (`PUT /v1/federation/site`) は loopback 限定のままにする。拠点の外から設定を入れるのは
  相互登録済みの Excubitor 依頼 `concordia-federation-site` だけで、本社側の手順は
  `tools/federation-provision-site.mjs` ([../setup/federation.md](../setup/federation.md))。token は依頼の記録に残さない。

## プロトコル (v1)

```
site → hq : {"v":1,"type":"hello","site_id":"...","token":"...","site_version":"..."}
hq → site : {"v":1,"type":"welcome","hq_version":"...","pending_events":N}
hq → site : {"v":1,"type":"event","seq":N,"payload":<opaque JSON>}
hq → site : {"v":1,"type":"config-snapshot","snapshot":{...}}   (link 確立直後の正本)
hq → site : {"v":1,"type":"config-update","snapshot":{...}}     (明示再配布された正本)
site → hq : {"v":1,"type":"ack","seq":N}
hq → site : {"v":1,"type":"error","code":"auth_failed|unsupported_version|invalid_frame|replaced|revoked","message":"..."}
```

- `ConcordiaEvent` とは独立したスキーマ。互換は `v` で管理する (設計書の未決事項を
  「専用スキーマ + バージョン」で確定)。
- hello は接続後 10 秒以内・先頭フレーム必須。トークン照合は定数時間
  (`secureValuesMatch`)、認証失敗は remote 単位のレート制限 (60 秒窓 5 回) + 監査ログ。
  トークン照合が通った remote の失敗記録は破棄する (成功後の再接続を弾かないため)。
  運用上の注意: remote は TCP 接続元アドレスなので、複数拠点が同じトンネル / 逆プロキシ
  を経由すると全拠点が 1 つの remote に見える (1 拠点の設定ミスが他拠点を 60 秒間
  弾きうる)。拠点ごとに経路を分けるか、拠点 ID 単位の制限へ切り替える (未実装)。
- 認証前の相手に資源を積ませない上限: 受信フレーム 8KB (`maxPayload`。ws 既定の
  100MB は使わない)、hello 待ち接続の同時数 全体 64 / remote あたり 4 (超過は `1013`)。
  remote 別上限が無いと、1 つの発信元が hello を送らない接続を張り替え続けるだけで
  全拠点の再接続を締め出せる。拒否理由の監査ログに出す相手由来の文字列は 120 文字で
  切る (ログ埋め対策)。
- event は seq 昇順で配送し、site は拠点 inbox (`federation_site_inbox`、migration 192) へ
  永続化できた後に ack、hq は seq 以下を削除する。処理に失敗しても inbox の行が残り、
  再起動・再接続・定期再試行で再処理する。処理済み seq の再送は ack のみで再処理しない。
  永続化できない間は ack しない (hq outbox に残り再送される)。
  ack は hq が実際に送った seq (接続ごとの `lastSentSeq`) で上限を切る — 認証済みの拠点でも
  未配送分を ack で消せないようにする (静かなイベント欠落の防止)。
  再接続直後は送信済み未 ack 分が再送されうる (**at-least-once**)。payload の解釈は
  Phase 2+ (Phase 1 では payload は不透明で、消費者側の冪等化は Phase 2 で定義する)。
- 死活は WS プロトコル ping/pong (本社が 25 秒間隔で ping、2 回無応答で切断)。拠点側も
  本社からの受信が 70 秒途絶えたら自分から terminate して再接続する (経路断・本社の
  異常終了は TCP が半開のまま close を起こさないため、拠点が「接続中」のまま固まるのを防ぐ)。
- 同一拠点の新規接続は旧接続を置き換える (`replaced`)。hq 側から切る場合 (`replaced` /
  `revoked`) はライブレジストリから即座に外す — 経路断で TCP が半開のままだと close が
  来ないので、失効済み拠点へ配送が続かないようにする。
- `revoked` / `auth_failed` を受けた拠点クライアントは再接続を止め、
  `reportError("federation", …)` で拠点側エラーチャンネルへ通知する
  (人間の再設定が必要なため、黙って畳まない)。
- 本社 listener の終了開始後は、hello 待ちを含む全ソケットを close 1001 で閉じ、
  受信済みのフレームや pong が遅れて届いても登録簿・outbox を操作しない。
  連合リンク試験は受信・認証拒否・ack の完了をイベントで観測する。
  回帰対応は `actio:bd7a85d7-5fd2-4134-a387-d4967d363735`。

## 設定配布 (Phase 2)

設定の正本は本社だけが持ち、拠点へは**接続ごとに組み立てた読み取り専用スナップショット**
として渡す。拠点から本社の設定を書き換える経路は無い。

- 配布単位は拠点の**担当担当サーバ** (`federation_sites.departments` = guild id の JSON 配列)。
  本社の `discord_config.guild_id` が担当に含まれない拠点へは Discord 設定を一切渡さない
  (`src/federation/config-snapshot.ts`)。担当判定を**値を読む前**に行うのは意図的で、
  「読んでから除外」形式だと除外漏れ 1 箇所で担当サーバ外の値が流出するため。
- 渡す Discord 設定キーは固定 allowlist (`FEDERATION_DISCORD_CONFIG_ALLOWLIST`、guild /
  category / forum / channel の id のみ)。`bot_token` 等の秘密は allowlist に無いので
  拠点へは出ない。delegation テンプレートは `id / call_name / title / target_provider /
  model` だけを渡し、`prompt_template` は本社に留める。
- 配布の契機は 2 つだけ: link 確立直後の `config-snapshot` と、管理 API
  (`POST /v1/federation/sites/:id/config`) による明示再配布の `config-update`。
  担当担当サーバの変更 (`PUT …/departments`) は自動再配布しない — 縮小した担当を拠点へ即時
  反映したい場合は再配布を明示的に呼ぶ。オフライン拠点への再配布は `delivered:false`
  を返し、次回の link 時に `config-snapshot` で追いつく。
- 拠点は受け取った正本を `.federation-config-cache.json` (既定は cwd、
  `configCachePath` で上書き可・`.gitignore` 済み) に保存し、オフライン起動時だけ
  これを使う。link 後は本社の値が唯一の正本として必ずキャッシュを置き換える。
  壊れた / 形式違反のキャッシュは読み捨てて未設定として起動する。

## 設定 (ロール設定は DB → env、全て opt-in)

listener と拠点クライアントの DB キー/API は [federation-role-settings.md](federation-role-settings.md) を正本とし、下表の env はフォールバックとして残す。outbox / Villa は従来どおり env で解決する。

| 変数 | 意味 |
|---|---|
| `CONCORDIA_FEDERATION_LISTEN=1` | 本社ロール: listener 有効化 |
| `CONCORDIA_FEDERATION_LISTEN_HOST` | listener bind host (既定 127.0.0.1) |
| `CONCORDIA_FEDERATION_LISTEN_PORT` | listener port (有効化時は必須) |
| `CONCORDIA_FEDERATION_HQ_URL` | 拠点ロール: 本社 URL (`wss://…`) |
| `CONCORDIA_FEDERATION_SITE_ID` | 拠点 ID (`[a-z0-9][a-z0-9-]{1,63}`) |
| `CONCORDIA_FEDERATION_SITE_TOKEN` | 発行済みトークン |
| `CONCORDIA_FEDERATION_OUTBOX_MAX` | outbox 上限行数 / 拠点 (既定 10000) |
| `CONCORDIA_FEDERATION_OUTBOX_TTL_SEC` | outbox TTL 秒 (既定 604800) |
| `CONCORDIA_VILLA_URL` | 拠点タグ解決に使う Villa の URL (既定 `http://127.0.0.1:17610`) |

## DB (v43 → v46)

- `federation_sites` — 拠点登録簿。`token_enc` は secret-box (`enc:v1:…`) で at-rest
  暗号化。status は `active | revoked`。`departments` (v45) は担当 guild id の JSON 配列
  (既定 `[]` = 設定を渡さない)。repo 境界で decode / 重複除去して `string[]` で返す。
  `villa_pc_id` (v46) は Villa の PC id (`state.pcs[].id`、既定 NULL = 拠点タグ無し)。
  PC 名ではなく id を持つのは、Villa 側の改名で対応が切れないようにするため。
- `federation_outbox` — 拠点別キュー。`seq` (AUTOINCREMENT) が配送順序。上限 / TTL
  超過は最古から破棄し、破棄件数を `reportError("federation", …)` でエラーチャンネルへ
  通知する。
- 情報保全台帳 (migration 192、運営エンジン項目 2。価値 UX-CC-W5 / UX-CC-S3、
  不変条件 CC-INV-03): `federation_site_inbox` (拠点: 受領 event)、
  `federation_site_outbox` (拠点: egress / mirror-open を送信前に永続化し、再接続後に
  同じ `request_id` で再送。結果が返れば削除)、`federation_hq_receipts` (本社: 受領台帳。
  同じ `(site_id, kind, request_id)` は 1 回だけ実行し再送には保存した結果を返す。
  実行中に落ちた行は再実行せず結果不明として返す。同じ id で中身が違う依頼は実行しない)。
  mirror-open の `request_id` は session_id から決定的に作る (結果喪失後の再依頼でも
  投稿を二重に立てない)。処理済み inbox と完了 receipts は 30 日で間引く。
  未受理の Discord イベント (本社 Gateway 自体が止まっている間) と inquiry /
  proposal 系フレームはこの保全の対象外 (Gateway 独立化は
  [federation-gateway-boundary.md](federation-gateway-boundary.md))。

## 拠点タグによる実行先指定

Session Forum は Villa の PC 名を拠点タグとして表示する。候補は `status = active` かつ
`federation_sites.villa_pc_id` が設定された拠点だけであり、PC 名は Concordia に固定せず
Villa `GET /api/state` の `state.pcs[].name` を使う。対応は PC 名 → `pcs[].id` →
`villa_pc_id` → site の順で解決する。

- 拠点タグは 1 個だけ有効で、複数なら曖昧として本社へ退避しエラーを記録する。
- 有効な拠点タグは担当サーバ (guild) ルーティングより優先する。タグがなければ従来どおり担当サーバで決める。
- 失効済み・対応づけのないPC名は拠点指定なしとして扱い、理由を warn する。
- Villa が停止・取得不能なら、有効な拠点の表示名 (無ければ site_id) を拠点タグ候補にする
  (§本社からのセッション起動)。例外は出さず、タグが無ければ既存の guild ルーティングを継続する。
- Discord の20文字・20個のタグ上限や既存タグとの衝突ではタグを作らず warn する。拠点タグは
  「あれば良い」扱いで、上限に当たっても作業種別等の必須タグ同期は止めない。
- 同一内容の warn は反復抑止する (レイアウト同期は定期実行、ingress は 1 メッセージごとに
  評価されるため、素通しだと errors チャンネルが同じ警告で埋まる)。

## 本社からのセッション起動 (Phase 4 の spawn 指示)

2026-10-06 neco 指示「本社から他拠点の Cc でセッションを開きたい」。本社の Session forum に
拠点タグを付けて投稿すると、本社では起動せず、その拠点の Cc がセッションを起動する。
拠点は Bot トークンを持たないので、スレッドへの投稿はすべて本社が egress で代行する。

| 責務 | 実装 |
|---|---|
| 本社 → 拠点の event payload (`spawn` / `ingress`) の型と検証 | `src/federation/remote-session-payload.ts` |
| スレッド台帳 (本社: スレッド → 拠点 / 拠点: スレッド → guild) | `src/federation/remote-thread-registry.ts` |
| 拠点側の処理 (起動・返信の注入・発言の中継) | `src/federation/remote-session-site.ts` |
| 拠点側の配線 (spawn API・sessions・eventBus) | `src/federation/remote-session-wiring.ts` |
| 本社側の振り分け (`routeForumSpawn`) と egress 許可 | `src/federation/runtime.ts` |
| 本社側の egress 送信 (スレッドは親 channel の webhook + thread_id) | `src/discord/federation-egress.ts` |
| forum 起動の差し込み口 (`routeRemoteSpawn`) | `src/discord/forum-spawn.ts` |

流れ:

1. 本社: forum 起動 (`executeForumSpawn`) は題名・本文を読んだ直後、拠点タグを `routeForumSpawn` に
   渡す。拠点に解決できて listener が動いていれば、スレッド台帳 (`federation.hq.remote_threads`) に
   スレッド → 拠点を記録し、`spawn` payload (題名・本文・ランタイムルールタグ・依頼者) を outbox へ
   積んで、スレッドに「拠点に依頼した」と返す。本社では起動しない。拠点指定が無い・listener 停止中は
   従来どおり本社で起動する。子会社 Bot は振り分けない。
2. 拠点: 連合クライアントの `onEvent` が payload を受ける。`spawn` はスレッド台帳
   (`federation.site.remote_threads`) に記録できたときだけ、forum 起動と同じ依頼文で自分の
   `/v1/admin/spawn-session` を呼ぶ (再送は冪等)。結果 (起動した / 失敗した) をスレッドへ返す。
   起動に失敗したら台帳から消し、再送で起動し直せるようにする。失敗ログには spawn-session の拒否理由を含める。
   {#SPEC-FED-REMOTE-SPAWN-CWD}
   起動場所: 本社は forum 起動の project 解決 (選択回答 → project code registry) で取れた project を
   `options.project` として渡す。**2026-12-06 (T7) から、これは拠点の作業場所の許可リストのキーとして扱い、
   場所は拠点が自分の許可リストから選ぶ** (SPEC-FED-SITE-WORKSPACES)。本社は `options.cwd` を送らず、拠点は届いても使わない。
   従来の「キーが無ければ拠点の主 workspace root で起動する」(`withSiteDefaultCwd`) は廃止した
   (作業ルート全体を本社の依頼で開かない)。
   起動前に拠点は操作した人を自分の持ち主と照合する (SPEC-FED-OWNER-CHECK)。
3. 本社: スレッドへの人の返信は既存の ingress 転送 (拠点タグで拠点へ) で `ingress` payload になる。
   拠点は台帳にあるスレッドだけを扱い、forum の最初の投稿 (message id = thread id) は spawn 本文と
   重複するので捨てる。起動元スレッド (`discord_source_channel_id`) が一致する稼働中セッションへ
   `discord:<user>:<message>` の source で注入する (人の入力として扱われる)。セッションが無ければ
   「準備中か終了」とスレッドへ返す。
4. 拠点: canonical `session.message` (create・assistant) のうち、起動元スレッドが台帳にあるものを
   1800 文字ごとに egress 要求で本社スレッドへ返す。
5. 本社: egress 要求は、台帳でそのスレッドをその拠点へ渡していれば担当サーバ設定に関係なく通す。
   それ以外は従来どおり担当サーバで検証する。
6. 本社: 通した egress は Discord ポート (`src/discord/federation-egress.ts`) が送る。宛先がスレッドなら
   webhook は親 channel / forum のものを使い `thread_id` を付ける (スレッド自身には webhook を作れない)。
   拒否・送信失敗は拠点へ返すだけでなく本社ログにも warn で残す (2026-10-11 MELPOT: スレッド宛ての
   egress が全て webhook 無しで失敗し、起動結果も発言も届かず「spawn できていない」に見えた)。
   {#SPEC-FED-EGRESS-THREAD}

依頼文での名指し (2026-10-06 neco 指示「GROMAC で xxxx やる、みたいな形で委託もできるように」): 拠点タグが無いときは、
題名か本文の先頭が「<拠点>で」(題名先頭の `[Cc]` などの括弧は飛ばす)、または `@<拠点>` を含む依頼をその拠点で起動する
(`resolveSiteFromText`)。拠点は有効な拠点の表示名か site_id と大文字小文字を区別せずに照らす。文中で拠点名に触れただけ
(「前に GROMAC で動いた件」など) は振り分けない。2 つ以上名指しされたら本社へ退避して warn する。拠点タグがあればタグを優先する。

### 操作した人の照合 (2026-12-06、別アカウント方針レビュー C3) {#SPEC-FED-OWNER-CHECK}

拠点のセッションは拠点の持ち主の個人契約で動く。本社経由で拠点へ届く AI 実行系の指令 (起動・返信の注入・質問カードへの回答) は、
**操作した人が拠点の持ち主本人のときだけ**通す。照合は本社と拠点の両側で行い、拠点は本社の判定を信用しない
(設計 v0.4 §6 不変条件「同じ照合を拠点側でも行う」)。

**拠点＝将来のワーカー。権限はワーカーの持ち主本人で決まる。管制とワーカーへの作り替えは段階 1〜3 の後続** (2026-12-06 の方針、案 A)。
拠点行きの操作 (拠点タグの付いた forum 投稿、`/spawn site:`、拠点スレッドへの返信と質問カードへの回答、聞き返しへの回答、保留の採用) の権限は
「その拠点の持ち主か」(`checkHqSiteActor`) だけで決める。本社の持ち主かは問わない (本社の持ち主でも拠点の持ち主でなければ拠点へ渡さない。
本社の持ち主でなくても拠点の持ち主なら渡す)。本社で起動・会話する操作は従来どおり本社の持ち主 (T4) で決める。

**W3 までは本社経由で拠点の個人契約を動かさない (2026-12-06 持ち主の判断 J7)。** 拠点の持ち主が本社の Discord から自分の拠点を動かす操作は、
署名付きの認可 (設計 v0.5 第 4 部 §3.6 の W3) を入れるまで認めない。それまで拠点は、自分の端末からだけ起動する。
理由: 本社が乗っ取られると、本社は持ち主を名乗る指令 (`actor` に持ち主の ID を入れた起動・返信) を作れ、下の照合では見分けられないため。
下の照合 (案 A) は残すが、拠点の個人契約での起動は T9a (Revisor のローカル PR #183。GitHub の PR の番号ではない) で `other` (`launch_via: "federation"`) として断る。
本社から届いた返信・回答・ingress は、T9a では断られない。返信は操作者の ID を出所にして注入され、inject の関所で持ち主の発言 (`self`) と判定される。
質問への回答は `answerQuestion` を直接呼ぶので、inject の関所を通らない。ミラー (`CONCORDIA_FEDERATION_SITE_MIRROR=1`) のときは、持ち主が自分の端末で起動した
セッションも台帳に載り、本社の返信が届く。これらを拠点の個人契約で断る変更は後続 (設計 v0.5 第 4 部 F14)。**F14 が入るまで、ミラーを有効にしない。**

**この照合で止まるもの・止まらないもの:** 本社の照合は本社の配線の誤り (別の人の発言を拠点へ流す・古い記録で渡す) を止める。
拠点の照合は、本社が正しく動いている前提で、本社が付けた操作者が拠点の持ち主かを確かめる。本社そのものが乗っ取られた場合
(本社が任意の `actor` を名乗れる場合) は止まらない。この残りの危険は、拠点の持ち主が署名した認可 (段階 3) を入れるまで残る。

| 責務 | 実装 |
|---|---|
| 照合の純関数 (本社側 / 拠点側)、拒否文、hello で名乗る持ち主の写し | `src/federation/site-actor.ts` |
| 拠点の持ち主 (env `CONCORDIA_OWNER_DISCORD_IDS` / `CONCORDIA_OWNER_SLACK_IDS`、T4) | `src/staff/owner-principal.ts` / `owner-principal-env.ts` |
| hello の `owner_ids`、payload の `actor` | `src/federation/protocol.ts` / `remote-session-payload.ts` |
| 拠点: 持ち主の写しを名乗る | `src/federation/site-client.ts` (`ownerIds`) / `runtime.ts` (`siteOwnerIds`) / `src/bootstrap/core.ts` |
| 本社: 写しを受けて照合し、`actor` を載せる | `src/federation/hq-listener.ts` (`recordSiteOwners`) / `runtime.ts` (`routeIngress` / `routeForumSpawn` / `routeSiteSpawn`) |
| 本社: 止めたことを返す (本社の会話にもしない) | `src/discord/ingress.ts` / `federation-question-interaction.ts` / `forum-spawn.ts` / `spawn-site-port.ts` |
| 拠点: 受けた指令を照合する | `src/federation/remote-session-site.ts` (`inputAuthority`) |

1. 拠点は hello に自分の持ち主の写し `owner_ids: [{platform, user_id}]` (env の持ち主のうち Discord の ID だけ。許した相手 (trusted) は含めない、最大 20) を載せる。
   本社はプロセス内だけで持ち (DB に残さない)、次の hello で置き換える。切断後も次の hello まで残す (未接続の拠点へ outbox で起動を積めるように)。
   拠点を失効させたら (`POST /v1/federation/sites/:id/revoke`) 写しを捨てる。
2. 本社は拠点へ渡す前に、Discord で確かめた操作者 (forum 投稿者・`/spawn` の実行者・返信の発言者・質問カードを押した人) が写しにいるかを見る。
   いなければ渡さず、本社でも起動・会話しない。理由を返す (発言は返信、カードは押した本人だけ、起動はスレッド / 受付返信)。
   写しが無い・空 (古い拠点、持ち主未設定の拠点、本社の再起動後まだ hello が無い) ときも渡さない (`site_owner_unknown`)。
3. 本社は `spawn` / `ingress` payload に操作者 `actor: {platform, user_id}` と期限 `expires_at` (送った時刻 + 600 秒、UNIX 秒) を載せる。
4. 拠点は `actor` を自分の持ち主 (env) と照合する (`isOwnerBy`)。`actor` が無い (古い本社)・持ち主でない・`actor` が Discord で `author_id` と食い違う・
   `actor.platform` が Discord でない (当面は Discord だけ受ける)・拠点の持ち主が未設定・`expires_at` が無いか過ぎている (拠点が止まっている間に
   outbox に溜まった古い指令) ときは受け付けず、理由を本社のスレッドへ返す。照合は起動・返信の注入・質問への回答のすべてで行う。
   同じ指令の再送 (at-least-once) では断りを 1 回だけ返す。断った起動のスレッドは拠点の台帳に残し、再送で起動し直さない。
5. 許可カード (ツールの許可) を本社で押して拠点へ返す経路は無い (拠点の許可要求は本社へ中継していない)。作るときは同じ照合を両側に入れる。
6. 拠点のスレッドへの発言は、そのスレッドの拠点の持ち主 (`isSiteOwnerForThread`) でなければ T6 の保留 ([conversation-hold](conversation-hold.md)) に入り、
   拠点へは渡らない。本社の持ち主でも拠点の持ち主でなければ保留に入る。保留を採用できるのはその拠点の持ち主だけで、採用した発言の `actor` は採用した人。
   本社の会話には流さない。
7. 本社側の起動の入口は、拠点行きに限って本社の持ち主の判定を拠点の持ち主の判定に置き換える。拠点タグ・依頼文の名指しの forum 投稿と
   `/spawn site:` は、拠点の持ち主なら本社の持ち主でなくても拠点へ渡る (`/spawn site:` は特権コマンドの判定から外し、`checkSiteSpawn` で照合する)。
   照合はスレッドや forum 投稿を作る前に行い、断ったら本人だけに返す。関係プロジェクトから拠点を選ぶ経路 (タグも名指しも無い依頼) は本社の持ち主の
   依頼に限る。`/spawn` の入力補完は今も本社の持ち主向け。
8. 拠点へ渡すのは本社が配送を記録したスレッド (スレッド台帳) だけ。拠点の担当部署の中でも、記録の無いスレッド・チャンネルの発言は
   拠点へも本社の会話へも渡さず黙って捨てる (`dropped`)。
9. forum の聞き返し (不足情報の質問) からの再開では、答えた人を操作者にする。起動先 (拠点) を聞いている質問には依頼者本人だけが答えられる。
   タグの付け替え (スレッドの更新) からの再開は拠点へ渡さない (「タグの変更では拠点へ渡さない」と返す)。

### 本社からの操作の停止 (2026-12-06、持ち主の判断 J7) {#SPEC-FED-SITE-HQ-INPUT-REFUSED}

持ち主の判断 (J7): **W3 (署名付きの認可) を入れるまで、本社の Discord から拠点を動かす操作は認めない。拠点は自分の端末からだけ起動する。**

- 起動: 拠点は本社からの起動を `other` (`launch_via: "federation"`) として断る ([個人契約での自動起動の停止](personal-contract-auto-stop.md))。
- 返信・回答: 拠点は、本社から届いた `ingress` (スレッドへの返信の注入・質問カードへの回答) を、個人契約で動くセッションへ渡さない。
  - 判定は、出所の文字列 (`discord:<ID>:…`) ではなく、連合の経路 (`ingress`) から来たという事実で行う。拠点は本社の返信を `discord:<ID>` の出所で注入していたため、
    出所で判定すると、持ち主の ID を載せた本社の返信が拠点の inject の関所を `self` として通ってしまう。
  - 対象は、拠点の inject の関所と同じ「個人契約のセッション」(`sessionRunsOnPersonalContract`。consult-api と `account=separate` 以外。宛先が見つからなければ個人契約)。
  - 本社から起動したセッション (この停止より前に起動したものを含む) と、拠点のセッションを映した投稿 (SPEC-FED-SITE-SESSION-MIRROR、`CONCORDIA_FEDERATION_SITE_MIRROR=1`) への返信の両方で止まる。映した投稿は「映すだけ」になり、本社からの入力は受けない。
  - 質問カードへの回答は inject の関所を通らない (`answerQuestion` を直接呼ぶ) ので、関所ではなくこの受け口で止める。
  - 本社のスレッドへは「拠点は本社からの操作を受け付けません（W3 まで）」の文を、1 セッションにつき 1 回だけ返す。2 回目以降は拠点のログにだけ残す。
  - 照合 (SPEC-FED-OWNER-CHECK) で断った指令は、従来どおり照合の理由を返す。照合を通った持ち主本人の返信・回答もここで止まる。
- 拠点のセッションの発言を本社へ映す流れ (egress) は変えない。本社では見えるが、本社からは操作できない。
- 再開の条件は W3 (拠点の持ち主が署名した認可) と、拠点のセッションの別アカウント化。

| 責務 | 実装 |
|---|---|
| 本社からの返信・回答を個人契約のセッションへ渡さない・断りの文を 1 回返す | `src/federation/remote-session-site.ts` (`runsOnPersonalContract`、`SITE_HQ_INPUT_REFUSED`) |
| 個人契約のセッションかの判定 (拠点の inject の関所と共通) | `src/personal-contract/session-contract.ts` |
| 判定の配線 | `src/federation/remote-session-wiring.ts` |

### 作業場所の許可リスト (2026-12-06、別アカウント方針レビュー C4) {#SPEC-FED-SITE-WORKSPACES}

本社は拠点の作業ディレクトリを指定できない。本社が送るのは許可リストのキー (`options.project`、調査の `project`) だけで、
場所は拠点が自分の許可リストから選び、拠点側で検証する。

| 責務 | 実装 |
|---|---|
| 許可リストの書式と選び方 (純関数) | `src/federation/site-workspace-allowlist.ts` |
| env の読み出しと実在するディレクトリへの解決 (adapter) | `src/federation/site-workspace-env.ts` |
| 起動で使う | `src/federation/remote-session-site.ts` (`resolveWorkspace`) / `remote-session-wiring.ts` |
| 調査で使う | `src/federation/inquiry-runner.ts` (`resolveWorkspace`) |
| `/spawn site:` の `cwd` を断る | `src/discord/commands/spawn-site.ts` |

1. 許可リストは拠点の env `CONCORDIA_FEDERATION_ALLOWED_WORKSPACES` だけで決める (反映は再起動)。本社・設定画面・API・AI セッションからは変えられない。
   書式は `;`・`,`・改行で区切った項目。`<key>` は拠点の作業ルート (拠点のローカル設定) 直下の同名ディレクトリ、`<key>=<絶対パス>` は指定のディレクトリ。
   キーは `[A-Za-z0-9][A-Za-z0-9._-]{0,63}`、大文字小文字は区別しない。
2. **未設定なら本社からの起動と調査をすべて断る (fail-closed)。** 配備の前に拠点の env を入れる。
3. キーが無い依頼は、許可リストが 1 件ならそれを使い、2 件以上なら断る (拠点が勝手に広い場所を選ばない)。
4. キーだけの項目は realpath で解き、作業ルートの外へ出るもの (シンボリックリンク・ジャンクション) は使わない。spawn-session には解決済みの `cwd` で渡す
   (template の既定 cwd より優先される)。
5. 解決は起動時に 1 回だけ行い、実体のパスを固定する (`pinSiteWorkspaces`)。起動後に設定 API で作業ルートを差し替えても場所は動かない。
   実行時は固定したパスが今も同じ実体のディレクトリかだけを確かめる。ドライブ直下・`/`・ホームディレクトリ・UNC (`\\server\share`) に
   解決された項目は使わず、ログで知らせる。見つからない項目も再起動まで使わない。
6. 断った理由は本社のスレッド・調査の結果に返す。拠点のパスは書かない。
7. 拠点で起動するセッションの依頼文の先頭に「作業範囲の制限」(許可リストのキーと cwd を示し、cwd 配下のみで作業する) を付ける。

### 互換 (古い本社・古い拠点との組み合わせ)

| 本社 | 拠点 | 起動・返信・回答 | 作業場所 | 活動報告 |
|---|---|---|---|---|
| 新 | 新 | 両側で照合して、持ち主の操作だけ通る | 拠点の許可リストから拠点が選ぶ | 配送したタスクの表の項目だけが届く |
| 新 | 古 (`owner_ids` を名乗らない) | 本社が渡さない (`site_owner_unknown`)。拠点を更新するまで本社から拠点を使えない | (届かない) | 古い形は本社で invalid_frame として読み捨てる (接続は切らない)。本社に保存済みの古い形の記録も読まず、次の記録で消える |
| 古 | 新 | 拠点が断る (`actor` か `expires_at` が無い)。本社のスレッドに「本社の Cc を更新」と返る | 古い本社の `cwd` は使わない | 新しい形は古い本社で invalid_frame として読み捨てる (接続は切らない) |
| 古 | 古 | 従来どおり (照合なし) | 従来どおり | 従来どおり |

配備の順: 拠点の env (`CONCORDIA_OWNER_*` と `CONCORDIA_FEDERATION_ALLOWED_WORKSPACES`) を入れる → 本社と拠点を同じ版へ更新する →
これまで拠点のセッションを本社へ映していた拠点では、本社の Session フォーラムに映した既存の投稿を消す (映すのは既定 OFF になり、
拠点は OFF のとき起動時に自分の台帳 `federation.site.session_mirrors` を消す。本社の投稿は自動では消えない)。
どちらが先でも、更新が揃うまで本社から拠点を使う操作は止まる (止まる側に倒す)。

### 本人の同意と本社へ出る項目 (2026-12-06、再レビュー 中 4) {#SPEC-FED-CONSENT}

同意の根拠: **ワーカー (拠点) が自分で本社へ接続しに行くことを、本人の同意とみなす。** 拠点は複数あり、ワーカーはそれぞれ個別に
接続する (ある拠点の接続が他の拠点の同意にはならない)。接続は拠点の持ち主が自分の Cc に本社の URL・拠点 ID・トークンを入れたときだけ
起きる。拠点で起動したセッションを本社へ映すのは接続とは別の同意で、拠点の env `CONCORDIA_FEDERATION_SITE_MIRROR=1` で別に ON にする。

接続で本社へ出る項目:

| 項目 | 目的 | 本社での保存期間 | 見られる人 |
|---|---|---|---|
| 持ち主の Discord ID の写し (hello の `owner_ids`) | 拠点行きの操作が拠点の持ち主のものかを本社で照合する | 本社のプロセス内だけ (DB に残さない)。次の hello で置き換え、拠点の失効・本社の再起動で消える | 本社の Cc の処理だけ (API・画面には出さない) |
| 配送したタスクの ID (本社のスレッド ID)・状態・開始と終了の時刻 | 本社の日報に、本社が配送したタスクの結果を載せる | 本社の記録は 180 日。日報の拠点欄 (`bullets.sites`) と本文の拠点の段落も 180 日で消す | 本社の運用者 (本社の Cc の loopback API と Web 画面の日報)。日報の本文を作る AI への入力にも入る |
| 結果の URL (GitHub の pull / issues / commit) | 配送したタスクの成果物を本社から辿れるようにする | 本社の記録は 180 日。日報には件数だけ載せ、URL は載せない | 本社の運用者。URL のリポジトリ名 (非公開リポジトリを含む) も見える |
| 拠点の Cc の版・OS (hello の `site_version` / `platform`) | 古い版の拠点との組み合わせを判断し、配布する設定を選ぶ | 本社の DB の拠点の行 (`federation_sites`)。拠点の行がある間 (失効しても行は残る) | 本社の運用者 (版は `GET /v1/federation` に出る。OS は本社の DB と設定の配布で使う) |
| 接続元のアドレス | tailnet 外からの接続を断る (CC-FED-T2)・失敗の回数を数える | 接続中の状態としてプロセス内に持ち、切断で消える。接続・拒否のログに残る (ログの保存期間に従う) | 本社の運用者 (ログ・接続の状態) |

本人 (拠点の持ち主) が、本社に残っている自分の記録を見る手段はまだ無い。別タスクで作る。

### `/spawn` の起動先 (2026-10-07 neco 指示) {#SPEC-FED-SPAWN-SITE}

「spawnコマンドにspawnする拠点を設定できるように」「拠点は タグを用意 / プロジェクトと関連させて自動で対象のマシンで動作させる /
特定できなければ対象選択UI出す」。本社 Bot の `/spawn` は次の順に起動先を決める (`src/discord/commands/spawn-site.ts` の
`decideSpawnTarget`)。

1. `site` 指定 (補完は有効な拠点) — 拠点 ID か表示名 (大文字小文字を区別しない) で解決する。未知・失効・同名複数は理由を返して起動しない。
2. `project` を担当する拠点 — 拠点ごとの担当プロジェクト (`GET/PUT /v1/federation/sites/:id/projects`、設定ストア
   `federation.site_projects`) に 1 拠点だけあればそこで起動する。
3. 担当拠点が複数 — 起動者だけが操作できる選択メニュー (担当拠点 + 本社、120 秒) を出す。時間切れは起動しない。
4. それ以外 (担当なし・project なし・`task` 付き・子会社 Bot) は従来どおり本社で起動する。`task` は Memoria の完了連携を本社しか持たないので
   自動では拠点へ渡さず、`site` 明示との併用は断る。

拠点へは forum 起動と同じ `spawn` payload に任意の `options` (provider / template / inject_prompt / model / effort / project / branch / cwd) を
載せて渡し、拠点はそれを自分の `/v1/admin/spawn-session` へ渡す (effort は provider ごとのキーへ寄せる)。古い拠点は知らないキーを読み捨てる。
team は拠点へ渡せないので、provider 起動は `project` か `cwd` を要求する。

発言と返信は本社の Session フォーラムの投稿で中継する (2026-10-11 neco「スレッドではなく、フォーラムでやり取りしてほしい」)。
Session フォーラムの投稿内で実行したらその投稿、それ以外 (通常チャンネル・Session フォーラム外のスレッド) は Bot が Session フォーラムに
投稿を立てる (`SiteSpawnForum`、最初の本文は依頼者と依頼内容)。Bot が立てた投稿は forum 起動の対象外なので本社では起動しない。
投稿を作れなければ拠点へ渡さず理由を返す。フォーラムの無い構成 (forum mode off) だけ従来どおり受付返信からスレッドを作る。本社はスレッド → 拠点を
台帳に記録し、そのスレッドへの人の返信はタグが無くても拠点へ届ける (`routeIngress` が台帳を先に見る。名指し起動のスレッドも同じ)。
listener 停止中は本社で代わりに起動しない。

Session forum の起動 (`executeForumSpawn`) も、拠点タグ・名指しで決まらなかった投稿は関係プロジェクトの解決後に同じ担当拠点を引く
(2026-10-07 neco「入れる」)。担当が 1 拠点ならその拠点へ渡し (ランタイムルールタグも渡す)、複数なら不足情報の聞き返しと同じカードで
起動先 (担当拠点 + 本社) を選んでもらい、選択値を override として再開する。担当拠点へ渡せなければ本社で代わりに起動せず理由を返す。
部署フォーラム (部署の起動既定を拠点へ渡せない) と子会社 Bot は対象外。

### 拠点のタイトル印 (2026-10-10 neco 指示) {#SPEC-FED-SITE-TITLE-MARK}

「本社は各拠点ごとのフォーラムを持ちたい」「それかタイトルに[拠点名(1文字)]つける / タイトルの方がいいかな」。拠点ごとの
フォーラムは作らず、本社の Session forum のスレッド名に拠点の印を付けて見分ける (`src/federation/forum-site-routing.ts`)。

- 印は拠点の表示名 (無ければ site_id) の先頭 1 文字を大文字にした `[M]` の形 (`siteTitleMark`)。
- 本社が拠点へ渡したスレッド (拠点タグ・名指し・担当プロジェクト・`/spawn site:`) は、渡せた後にスレッド名の先頭へ印を付ける
  (`markSiteTitle`、すでに同じ印で始まれば付けない、100 文字で切る)。改名の失敗は warn だけで、起動の依頼は取り消さない。
- 題名の先頭が 1 文字の括弧 (`[M] ...`) で、その印が有効な拠点 1 つにだけ当たれば、その拠点で起動する (`resolveSiteFromTitleMark`)。
  名指し (「<拠点>で」/ `@<拠点>`) より先に見て、拠点タグがあればタグを優先する。頭文字が同じ有効拠点が複数あれば本社へ退避して warn する。
  `[Cc]` のような 2 文字以上の括弧は印として読まない。失効済みの拠点は印の照合に入れない。

### 拠点で起動したセッションを本社へ映す (2026-10-11 neco 指示) {#SPEC-FED-SITE-SESSION-MIRROR}

「MELPOT側のフォーラムでspawnしていた。本社側でも投稿できるようにしてほしい」。拠点が自分の Discord (拠点のフォーラム) で
起動したセッションは本社に投稿が無く、本社からは見ることも返信することもできなかった。拠点のセッションを本社の Session フォーラムへ映す。

| 責務 | 実装 |
|---|---|
| 依頼・応答のフレーム (`mirror-open-request` / `mirror-open-result`) | `src/federation/protocol.ts` / `hq-listener.ts` / `site-client.ts` |
| 本社: 投稿を立てて台帳に載せる | `src/federation/hq-session-mirror.ts` (Discord 実体は `bot.ts` が opener を注入) |
| 映した投稿の台帳 (本社 `<site>:<session>` / 拠点 `<session>` → 投稿) | `src/federation/session-mirror-store.ts` |
| 拠点: 映す判断・発言の転送・返信の注入 | `src/federation/remote-session-site.ts` / `remote-session-wiring.ts` |

1. 拠点: `session.started` で、起動元スレッド (`discord_source_channel_id`) を持ち、そのスレッドが本社から渡されたもの
   (スレッド台帳にある) ではないセッションだけを映す。題名は作業内容 → プロジェクト → 作業フォルダ名の順。本社自身 (拠点ロールでない Cc) は映さない。
2. 本社: 有効な拠点からの依頼だけ受け、Session フォーラムに Bot が `[拠点の印] 題名` の投稿を立てる。投稿はスレッド台帳
   (`federation.hq.remote_threads`) に拠点として記録する。これで拠点の発言 (egress) が通り、投稿への人の返信は既存の ingress 転送で拠点へ届く。
   同じセッションの再送には同じ投稿を返す。Bot が立てた投稿は forum 起動の対象外なので本社では起動しない。
3. 拠点: 返ってきた投稿を台帳 (`federation.site.session_mirrors`) とスレッド台帳に記録する。AI の発言は、本社から起動したスレッドが
   無ければ映した投稿へ返す。映した投稿への返信は、そのセッションが稼働中なら注入し、終わっていれば「準備中か終了」と返す。
4. 本社が断った・連合リンクが切れていたときは映さず warn だけ残す (セッション自体は拠点で動き続ける)。
5. **2026-12-06 (T7) から既定 OFF。** 拠点の env `CONCORDIA_FEDERATION_SITE_MIRROR=1` (拠点の持ち主が有効にしたとき) だけ映す。
   映す題名、本社へ返す発言 (本社から起動したスレッドの分も含む)、質問カードの文面は、秘密情報 (秘密鍵・クラウドの鍵・JWT・Discord の
   webhook と Bot トークン・接続文字列の資格情報など) を伏せてから送る (`src/federation/federation-redact.ts`)。

拠点タグの候補: Villa から PC が取れれば従来どおり PC 名。取れない (Villa 停止・API 不一致) ときは
有効な拠点の表示名 (無ければ site_id、20 文字で切る) をタグにし、同じ名前で解決する
(`siteNameTagsOf` / `resolveSiteFromSiteNameTags`)。曖昧なら本社へ退避して warn する。

運用の前提 (人の設定): 本社の listener 有効化 (ポート・待ち受けアドレス)、各拠点 Cc の本社 URL・
拠点 ID・トークン。拠点側に別の Discord Bot を同じ guild へ繋いでいる構成は想定しない (二重投稿になる)。

### 日報は本社だけで更新し、拠点の作業は本社へ送る (2026-10-14 neco 指示) {#SPEC-FED-SITE-ACTIVITY}

「日報は本社のみで更新する / 各拠点がやったことは別途本社に送る処理を追加」「AとB両方」。拠点も本社と同じ Cc を動かしており、
日報の生成と LUDIARS ダッシュボードの日報 cron が拠点でも走っていた (拠点ごとに重複した PR、本社の日報に拠点の作業が載らない)。

| 責務 | 実装 |
|---|---|
| A: LUDIARS ダッシュボードの日報 (`ludiars-status-daily`) を拠点で発火しない | `src/scheduler/cron-jobs.ts` (`hqOnly`) / `cron-scheduler.ts` (`isSiteRole`) |
| B: 拠点では Cc の日報 (day_reports) を生成しない | `src/daily/scheduler.ts` (`isSiteRole`) |
| 拠点の作業記録の組み立て・本社の拠点欄の要約 (純関数) | `src/daily/site-activity.ts` |
| 送信フレーム (`activity-report`、拠点 → 本社、応答なし) | `src/federation/protocol.ts` / `hq-listener.ts` |
| 拠点: 今日・昨日の記録を 30 分ごとに送る | `src/federation/site-activity-reporter.ts` |
| 本社: 拠点・日付ごとの台帳 (後着で上書き、`federation.hq.site_activity`) | `src/federation/site-activity-store.ts` / `runtime.ts` |
| 本社の日報に拠点ごとの欄 (`bullets.sites`) | `src/daily/generator.ts` / `aggregator.ts` |

1. 拠点ロールかどうかは周期・発火のたびに見る (連合の設定は再起動なしで変わる)。拠点ロールでない Cc (本社・単独運用) の動作は変えない。
2. 拠点は今日と昨日のセッションを、新しい順に最大 80 件、題名・リポジトリ・ブランチ・provider・状態・開始/終了・時間と、提出した PR (下記) だけ送る。総数は別に送る。
   metadata・イベント本文・transcript は送らない。連合リンクが切れていれば送らず、次の周期で送り直す。
3. 本社は有効な拠点からの記録だけを保存し、同じ拠点・日付は後着で上書きする。失効・停止中の拠点の記録は日報に載せない。
4. 本社の日報は本社のセッションの集計とは別に、拠点ごとの欄を持つ (本社の session_count 等に拠点の数を混ぜない)。
   日報の再生成は従来どおり 4 時間の鮮度判定に従うので、拠点の記録が日報に入るまで最大 4 時間かかる。
5. 古い本社は `activity-report` を認証後の未知フレームとして読み捨てる (接続は切らない)。本社を先に更新する。

#### 配送したタスクだけ・表の項目だけにする (2026-12-06、別アカウント方針レビュー C5) {#SPEC-FED-SITE-ACTIVITY-DELIVERIES}

**上の 2.・5. と下の PR の節の項目は、この節で置き換える。** 拠点の持ち主が自分で始めた作業は本社へ送らない (設計 v0.4 §6 の Worker→HQ 項目表)。

| 責務 | 実装 |
|---|---|
| 配送したセッションだけを選ぶ・記録を組み立てる (純関数) | `src/federation/site-activity-reporter.ts` (`deliveredSessionsOf`) / `src/daily/site-activity.ts` (`buildSiteDayActivity` / `toActivityResults`) |
| 配送 ID (= 本社のスレッド ID) を拠点の記録から引く | `src/federation/remote-session-wiring.ts` (`hqDeliveryIdOf`) / `src/bootstrap/core.ts` |
| wire の形 (表の項目以外は拒否) | `src/federation/protocol.ts` (`activityDeliverySchema` / `activityResultSchema`) |
| 本社: 自分が配送したスレッドの分だけ残す・保存期間 | `src/federation/runtime.ts` (`handleActivityReport`) / `site-activity-store.ts` (`SITE_ACTIVITY_RETENTION_SEC`) |

1. 拠点が送るのは、本社から起動されたセッション (拠点の remote thread 台帳に本社のスレッドが記録されているもの) だけ。
   持ち主が自分で始めたセッションは件数にも数えない。
2. 1 件の項目は `delivery_id` (本社のスレッド ID)・`status`・`started_at`・`ended_at`・`results` (任意) だけ。
   題名・リポジトリ・ブランチ・provider・時間・拠点のセッション ID は送らない。総数は `delivery_count`。
3. `results` は成果物の参照だけ: GitHub の URL (`{kind:"url"}`) か、拠点の中で引ける ID (`{kind:"site-artifact", id:"local-pr:<番号>"}`)。
   URL は `https://github.com/<owner>/<repo>/(pull|issues|commit)/<id>` の形だけを通し、利用者情報・クエリ・フラグメントを落とす (拠点と本社の両方の schema)。
   PR の題名・状態は送らない。**リポジトリ名は URL に含まれるので本社に届く** (非公開リポジトリでも)。本社ではこの記録が本社の保存・
   日報の生成 (AI への入力を含む) に使われるため、非公開リポジトリの名前が本社の DB と日報の AI 入力に入る。
   上限は 1 件 5 個・1 報告 120 個、件数 80・48KB は従来どおり。`status` は決まった値 (enum) だけ。
4. wire の schema は strict で、表に無い項目を含む報告は本社が invalid_frame として読み捨てる (接続は切らない)。
5. 本社は自分がその拠点へ配送したスレッド (本社の remote thread 台帳で siteId が一致するもの) の分だけを残す。他は捨てて `delivery_count` からも引く。
6. 本社の保存は 180 日 (`SITE_ACTIVITY_RETENTION_SEC`)。過ぎた記録と旧形式 (`sessions` を持つ) の記録は読まない。本社は起動時と
   以後 24 時間ごとに掃除し (`sweep`)、過ぎた記録と旧形式の記録を消す。
   データ保持の共通設定 (T8) を入れるときは `createSiteActivityStore(settings, log, { retentionSec })` に渡す。
7. 本社の日報の拠点欄は「配送したタスク」(件数・`<#スレッド>` と状態・結果の件数) だけにする。合計時間と結果の URL は載せない。
   日報の `bullets.sites` も同じ保存期間で掃除し、旧版の形 (`sessions`・`results`・`prs` を持つ) は起動時に外す
   (`DayReportsRepo.pruneSiteSections`)。同じ行の本文 (`summary_md`) からも拠点の段落 (`## 拠点:` などの見出しで始まる段落) を外す。
   外した後も拠点の記述が残る本文 (見出しで段落を特定できない AI の本文) は、拠点の欄を除いた bullets から template で作り直す
   (`src/daily/site-summary-prune.ts`)。

#### 提出した PR を含める (2026-10-14 neco 指示「拠点から送る記録に PR を含めますが、公開情報にする場合はチェックをかけます」)

> 2026-12-06 (C5) で項目を置き換えた (上の節)。以下は経緯として残す。

上の未確定事項 (送る項目に提出した PR を含めるか) への回答。タスク: Actio `actio:1f93d2a7-733a-423d-9b97-492f8e0e660a`。

| 責務 | 実装 |
|---|---|
| セッションと PR の対応付け (純関数) | `src/daily/site-activity-prs.ts` (`indexSessionPrs`) |
| PR の項目・件数とバイトの上限 | `src/federation/protocol.ts` (`activityPrSchema` / `ACTIVITY_SESSION_MAX_PRS` / `ACTIVITY_REPORT_MAX_PRS` / `ACTIVITY_REPORT_MAX_BYTES`) / `src/daily/site-activity.ts` (`buildSiteDayActivity`) |
| 拠点: 送信時に PR を引く | `src/federation/site-activity-reporter.ts` (`listSessionPrs`) / `src/bootstrap/core.ts` |
| 本社: 拠点欄の PR (同じ PR は 1 件) | `src/daily/site-activity.ts` (`summarizeSiteActivity`) / `src/daily/generator.ts` |
| 受け入れ契約 (observe、Augur `site-activity-prs-C-1` / `C-2`) | `src/daily/site-activity-prs.contract.ts` / `site-activity-build.contract.ts` / `ontime-runtime.ts` |

1. 各セッションに、そのセッションが提出した PR を `prs` として載せる。項目は出所 (`local` = Revisor の local PR / `github` = Cc の PR 記録)・
   リポジトリ・番号・題名 (150 文字)・状態・URL (http(s) だけ。local PR は持たない) だけ。本文・差分・審査理由・CI の詳細は送らない。
2. セッションと PR の対応は Cc の既存の記録だけから取る。local PR は Revisor の提出元 `sessionId`、GitHub PR は `pr_records.author_session_id`。
   提出元が分からない PR は載せない。同じ PR (出所・リポジトリ・番号) は 1 件にし、新しい順にセッションあたり 5 件まで。
3. 上限: セッションあたり 5 件・1 報告あたり 120 件 (本社の検証で超えたら報告ごと拒否)。直列化した報告が 48KB を超えるときは、拠点が古いセッションから落として送る
   (本社の受信上限 64KB を超えると連合リンクごと切れるため。総数は `session_count` に残る)。
4. PR の取得に失敗したとき (Revisor 停止など) は PR なしで送る。作業記録の送信は止めない。
5. 後方互換: `prs` は任意項目。旧版の拠点 (PR を送らない) の報告も受け付け、拠点欄の PR は空になる。
   旧版の本社はセッションの未知項目を拒否するので、新しい拠点の報告は警告とともに読み捨てられる (接続は切れない)。本社を先に更新する。
6. 本社の日報の拠点欄 (`bullets.sites[].prs`) に、その拠点のセッションの PR を重複なしで載せる。template 版の日報にも PR の行を出す。

#### 公開時のチェック {#SPEC-FED-SITE-ACTIVITY-PUBLIC}

2026-10-14 時点の調査では、日報と拠点の記録が Cc の外へ公開される経路は無い。日報は `day_reports` に保存され、
loopback の `/v1/daily-reports` と Web UI だけが読む (Discord・Tabula・Memoria への投稿や公開 API は無い。Memoria・Tabula の
リポジトリにも `/v1/daily-reports` の利用は無い)。日報の本文生成で入力を claude CLI に渡すのは公開ではない。
`ludiars-status-daily` (LUDIARS ダッシュボードの日報) は Cc の日報・拠点の記録を読まない。

規則: 日報・拠点の記録 (特に拠点の PR) を Cc の外へ公開する経路を新たに作るときは、出す前に次を必須とする。

- 既存の漏洩チェック (公開リーク監査の登録語 = 秘匿語辞書 `.claude/state/confidential-terms.json`、AIFormat leak-checker と同じ形式) を
  題名・リポジトリ名・ブランチ名に通し、引っかかった項目は伏せる。
- 非公開リポジトリの PR は公開経路に出さない (公開かどうかを判定できないリポジトリも出さない)。
- 公開経路の実装は、この節に経路と判定の実装を追記してから行う。

### 拠点のローカル Claude/Codex の週間使用量 — 撤去 (2026-12-06) {#SPEC-FED-SITE-USAGE}

2026-10-27 の指示で、拠点が provider (`claude-code` / `codex-cli`) ごとのプラン名・週間リミットの使用率とリセット時刻・直近 7 日のトークンを
15 分ごとに本社へ送り (`usage-report` フレーム)、本社が `federation.hq.site_usage` に保存してコストチャンネルに掲示していた。
2026-12-06 の別アカウント方針レビュー (C2、neco 決定) で、個人契約のプラン・使用率・リセット時刻は端末の外に出さないと決めたため撤去した。
本社に出してよいのは別アカウント (組織名義の API キー) の使用量だけで、その経路は別途設計する。

2026-12-24 の決定 (利用者「集める」) で、個人契約の Nexus が動かした仕事のトークン数だけは本社へ集めてよいことにした。見えるのは管理者と本人だけ。
プラン名・使用率・リセット時刻を端末の外に出さない決まりと、`usage-report` を捨てる扱い (下の 1〜5) は変わらない。
集め方は C++ 版の計画 ([2026-12-14-cpp-rewrite.md](../plan/2026-12-14-cpp-rewrite.md) の §9) に書く。

1. 拠点は `usage-report` を送らない (送信の組み立て・定期送信・7 日トークン集計を削除)。
2. 本社は古い拠点から `usage-report` が届いても捨てる。受信スキーマは `v` / `type` 以外を落とす (`RETIRED_FRAME_TYPES`、`src/federation/protocol.ts`) ので、
   本文の値は保存・転送・ログのどこにも渡らない。接続は切らず、死活 (最終受信時刻) だけ更新する。ログには「廃止フレーム受信、拠点の更新が必要」を
   拠点 ID と種別だけで 1 接続につき 1 回出す (`src/federation/retired-frame-notice.ts`。値は出さない。毎回は出さない)。
3. 本社のコストチャンネル本文 (Discord / Slack 共通) に「拠点の週間使用量」節は出さない。
4. 旧本社が保存した値 (schema_meta の `federation.hq.site_usage`) と、撤去した C1 経路で記録した Claude の利用枠 (`cost_limit_samples` の
   `provider = claude-code`) は、DB を開くとき (`openDb`) に消す (`src/db/retired-personal-usage-purge.ts`。残っていなければ 0 件で終わる)。
   スキーマは変えないので番号付き migration にはしない。消すときはその接続だけ `secure_delete` を有効にして消した領域を 0 で上書きし、
   1 件以上消したら `wal_checkpoint(TRUNCATE)` で WAL を切り詰める。VACUUM は起動を長く止めるので自動ではかけない。
5. 後方互換: 新しい拠点は送らないので、古い本社にも影響は無い。古い拠点は新しい本社へ送り続けるが、上の 2 で捨てられる。

#### 撤去後の運用作業 {#SPEC-FED-SITE-USAGE-CLEANUP}

コードで消せない複製・履歴は人が確認して消す。

1. 全拠点を新版へ更新する。更新漏れの拠点は本社ログの「federation retired frame received」(拠点 ID 付き) で分かる。
2. 本社の DB の複製 (`.bak` などのバックアップ、退避コピー) を確認する。消去より前に取った複製には値が残るので、不要なら削除し、
   残すものは新版で開いて消去を通す。
3. 必要なら保守窓で VACUUM をかける (Cc を止めて Excubitor の peer operations で stop → VACUUM の CLI → start。nightly-vacuum.ts の手順と同じ)。
   secure_delete で上書き済みなので必須ではない。`wal_checkpoint(TRUNCATE)` が他の読み手に阻まれた場合 (起動ログの `walCheckpointed: false`) は行う。
4. 本社チャンネルの履歴を確認する。cost チャンネルの本文 (拠点の週間使用量・各 provider の残量・プラン・リセット)、活動チャンネルの上限接近通知、
   チームのコスト報告、予算の DM に残量・費用が残っていれば削除する。チャンネルの保存ログ (`logs/channel-archives`) にも同じ本文があれば削除する。
5. Slack の cost Canvas (「コスト」Canvas) が残っていれば削除する (`slack_config` の canvas_id の行は残っても害はない)。

### 本社と拠点で同じフォーラム投稿・通常セッションと同じ操作感 (2026-10-12 neco 指示) {#SPEC-FED-SITE-FORUM-PARITY}

「本社と拠点で同じフォーラムとして投稿されるようにしてほしい」「通常のセッションと同じDiscordでの操作感にする」
「メンションは起動したほうにつける」。`/spawn site:melpot` で起動したセッションの本社スレッドは、 拠点の発言が
"Concordia" 名義の文字だけで、 質問のボタンが無く、 誰にもメンションされなかった。 拠点のフォーラム投稿には
本社で書いた返信が出ず、 拠点で書いた返信は本社に出なかった。

- 価値: どちらの Discord から見ても同じ会話として読め、 いつもの操作 (ボタンで回答・返信で指示) ができる。
- 状態所有者: セッションと質問 (回答済みか) の正本は拠点。 本社は質問を保存せず、 スレッド台帳に起動者だけを持つ。
- 不変条件:
  - 拠点の AI 発言と質問は、 通常セッションと同じ webhook 名・アイコン (`buildDiscordWebhookIdentity`) で本社に出る。 名前を送らない古い拠点は従来どおり "Concordia"。
  - 質問は本社でも埋め込み + 選択肢コード付きボタン (5 択以下) / 選択メニュー (6 択以上・複数選択) のカードになる。
    押した回答は ingress の `answer` で拠点へ返り、 拠点は通常の回答処理 (`answerPendingQuestion`) で答える (拠点のカードも解決される)。
    回答済み・閉じた質問は拠点が断り、 本社スレッドへ理由を返す。 自由回答は投稿への返信で行う。 計画承認は送らない。
  - メンションは起動した側にだけ付く。 本社から起動したスレッドは、 本社がスレッド台帳の起動者 (`requesterId`) を
    メンションする (拠点はメンションを求めるだけで ID を送らない)。 拠点の Discord の質問カードは、 本社から起動したセッションでは依頼者をメンションしない。
    拠点で起動して映した投稿は起動者を持たないので、 本社ではメンションしない。
    **CC-FED-EGRESS-MENTION-01**: protocol の passthrough で残った拠点申告の `mention_user_id` は、
    runtime の executor 呼出し前に必ず除去する。本社台帳から `requesterMentionFor` が返した ID だけを付ける。
    `mention_requester` が無い・false・台帳に依頼者が無い場合は、配送オブジェクトにこのキーを含めない。
    元の受信フレームと他の未知フィールドは維持する。関連: [修正・検証記録](../tasks/2026-10-13-federation-egress-mention.md)。
  - (2026-12-06 J7) 拠点の個人契約のセッションへは、本社で書かれた返信・回答を渡さない (SPEC-FED-SITE-HQ-INPUT-REFUSED)。以下の返信・回答の受け渡しは、個人契約ではないセッションだけに残る。
  - 本社で書かれた返信は、 拠点のセッションに注入すると同時に、 拠点のフォーラム投稿へ「<名前> (本社)」で出る。
    拠点の Discord で書かれた人の発言は「<名前> (<拠点>)」で本社へ出る。 本社から届いた返信の写しは本社へ送り返さない (注入 source で区別)。
  - 本社で書かれた返信には、 拠点のセッションがそれを読み込んだ (注入 source を持つ user 発言になった) 時点で、 本社のメッセージに ✅ が付く
    (通常セッションの inject ✅ と同じく、 届いただけでは付けない。 2026-10-12 neco「本社からメッセージ投稿した際にチェックマークがつかない」)。
    拠点は egress の `ack_message_id` で頼み、 本社は投稿せずにリアクションだけ付ける。 質問への回答 (ボタン) は対象外。

| 責務 | 実装 |
|---|---|
| egress の任意項目 (`username` / `avatar_url` / `mention_requester` / `question` / `ack_message_id`)・ingress の `answer` | `src/federation/protocol.ts` / `site-client.ts` / `remote-session-payload.ts` |
| 本社: 起動者の記録とメンション先の決定 | `src/federation/runtime.ts` / `remote-thread-registry.ts` (`requesterMentionFor`) |
| 本社: 名前・アイコン・メンション・質問カードの描画 | `src/discord/federation-egress.ts` / `federation-question.ts` |
| 本社: カードの回答を拠点へ返す | `src/discord/federation-question-interaction.ts` |
| 拠点: 名前付き発言・質問・人の発言の転送、 回答と本社返信の受け取り | `src/federation/remote-session-site.ts` / `remote-session-wiring.ts` / `remote-question.ts` |
| 拠点: 名前・回答・返信表示の注入 | `src/bootstrap/core.ts` |

復旧: 本社・拠点のどちらかが古い版でも、 知らない項目は読み捨てて従来の文字だけの中継に戻る。 両方を更新すれば揃う。 ただし拠点だけ新しいと、 古い本社は `ack_message_id` を読み捨てて "✅" を文字として投稿する (本社を先に更新する)。

### 本社の社員名簿の役職を拠点へ配る (2026-10-12 neco 指示) {#SPEC-FED-STAFF-ROLES}

「MELPOTのDiscordで権限が無いといわれるが権限はあるはず」→「本社の名簿を配る」。拠点の名簿は拠点の Discord に
触れた人を「ヒラ社員」で記録するだけなので、本社で管理職の人も拠点では `/end-session` が `session_end` 不足で拒否された。

- 状態所有者: 役職の正本は本社の社員名簿 (`staff_members`)。拠点は受け取った写しを `schema_meta` の
  `federation.site.hq_staff_roles` に置く (本体・chat worker・Discord のどのプロセスの `StaffRepo` からも読める)。
- 不変条件:
  - 本社は設定 (config-snapshot / config-update) に、役職を持つ人 (管理職・役員) の platform・ID・役職だけを載せる (`staff_roles`)。
    名前・メモ・アクセス時刻は渡さない。ヒラ社員は送らない (拠点の既定と同じ)。
  - 拠点の権限判定 (`StaffRepo.roleOf`) は、拠点の名簿と本社の役職の高いほうを使う。拠点の名簿で上げた役職は下げない。
    壊れた値・形の違う行は捨て、権限を与える側に倒さない。
  - 本社は名簿の役職が変わったら、つながっている有効な拠点へ設定を配り直す (設定の監視周期、既定 10 秒)。
    拠点はつながった時点で最新の設定を受け取り、オフライン起動時は前回の設定 (キャッシュ) の役職を使う。
  - 拠点ロールを外したら、本社の役職は権限判定に使わない (空にする)。
- 互換: 古い本社は `staff_roles` を送らず、拠点は本社の役職なし (従来どおり) で判定する。古い拠点は `staff_roles` を含む設定を
  形の違う設定として読み捨て (warn)、前回の設定のまま動く。両方を更新すれば揃う。

| 責務 | 実装 |
|---|---|
| 設定の `staff_roles` | `src/federation/protocol.ts` / `config-snapshot.ts` (`readHqStaffRoles`) / `config-cache.ts` |
| 本社: 変更時の配り直し・拠点: 受け取った役職の保存 | `src/federation/runtime.ts` |
| 役職の写しの読み書き・高いほうの判定 | `src/staff/hq-staff-roles.ts` / `src/db/staff-repo.ts` (`roleOf`) |
## API (loopback /v1 面のみ)

- `GET /v1/federation` — listener 有効フラグ + 拠点一覧 (登録情報 + 担当担当サーバ +
  ライブ接続状態 + 未配送数)。トークンは返さない。
- `POST /v1/federation/sites` `{site_id, name?}` — 登録 + トークン発行。平文トークンは
  この応答のみ。
- `POST /v1/federation/sites/:id/revoke` — 失効 + 接続中なら切断。
- `PUT /v1/federation/sites/:id/departments` `{departments: string[]}` — 担当 guild の
  設定 (重複は除去、最大 100 件)。未登録拠点は 404。配布はしない。
- `PUT /v1/federation/sites/:id/villa-pc` `{villa_pc_id: string | null}` — 拠点タグに使う
  Villa PC の対応設定 (`null` で解除)。未登録拠点は 404。
- `POST /v1/federation/sites/:id/config` — 現在の設定を明示再配布。応答の `delivered` は
  live 接続へ `config-update` を送れたか (オフライン / listener 無効なら false)。
  失効済み / 未登録拠点は 404。
- `POST /v1/federation/inquiries` `{target, prompt, project?, timeout_sec?}` — 拠点間ワンショット調査
  (SPEC-FED-INQUIRY)。結果を待って `{ok, executed_by, output, error, duration_ms}` を返す。失敗は 502、
  不正な依頼は 400、連合未構成は 503。

## 拠点間ワンショット調査 (2026-10-11 neco 指示) {#SPEC-FED-INQUIRY}

依頼: 「連合で各拠点同士がワンショットで調査内容などを軽量に実行できるようにする」。
背景: MELPOT のセッションが起動しない件で、本社から MELPOT の Cc ログを読む手段が無く、原因の切り分けが
拠点の人に頼るしかなかった。セッション (スレッド・Lictor・Discord 中継) を立てずに、 1 回の問い合わせで
相手拠点の状態・ログ・コードを調べて答えだけ返す経路を足す。

- 価値: 拠点の中を、相手の人手を使わず 1 回の依頼で読み取って答えを得る。
- 不変条件:
    - 依頼を受けた側は `claude -p` を 1 回だけ、読み取り専用の道具 (Read / Grep / Glob) で動かす。
    起動先は `src/rules/claude-launch.ts` が決める (規則の実行 `claude-runner` と共通): PATH の `claude.exe` → npm 版の
    `claude.cmd` が指す `cli.js` を Node で直接 → ネイティブ版の既定位置。cmd.exe は挟まない
    (2026-10-11 MELPOT: npm 版しか無く `spawn claude.exe ENOENT` で調査も注入前の検査も動かなかった)。
    書き込み・Web・サブエージェントは `--disallowedTools` でも塞ぐ (`src/federation/inquiry-policy.ts`)。
  - 拠点同士は本社が中継する (拠点は本社にしか繋がっていない)。本社は依頼の origin を送信元拠点と照合し、
    結果は依頼を渡した宛先からのものだけ受け付ける (なりすまし・横取りの防止)。
  - 依頼・結果は outbox を使わない直接フレーム (`inquiry-request` / `inquiry-result`)。切断中は即失敗、
    結果不明は依頼元の期限切れで終わり、再送しない。古い Cc は未知フレームを読み捨てるので期限切れになる。
  - 実行は 1 拠点 1 本、待ち行列 3 本まで。超えたら busy で断る。期限は 30〜600 秒 (既定 300)、結果本文は 64,000 文字まで。
  - 作業ディレクトリは実行側の作業場所の許可リスト (SPEC-FED-SITE-WORKSPACES、env `CONCORDIA_FEDERATION_ALLOWED_WORKSPACES`) から
    `project` をキーとして選ぶ (2026-12-06 C4)。許可リストに無い・未設定・キー無しで 2 件以上なら `inquiry refused: ...` で断り、
    claude は起動しない。「無指定は最初の作業ルート」は廃止した。
  - 依頼元へ返す本文は秘密情報を伏せ (`src/shared/redact-secrets.ts` に加えて `src/federation/federation-redact.ts` の秘密鍵・クラウドの鍵・
    JWT・Discord の webhook と Bot トークン・接続文字列の資格情報)、実行側の作業ディレクトリのパスを `<workspace>` に置き換え、
    16,000 文字 (`INQUIRY_RETURN_MAX_OUTPUT`) に切り詰める。
    wire の上限 64,000 文字は互換のため据え置き (古い実行側の結果も受ける)。エラー文 (実行中の例外の文面を含む) も同じく伏せる。
  - **受付 (2026-12-06 T7、`src/federation/inquiry-intake.ts`)。** `inquiry-request` は依頼した人 `actor: {platform, user_id}` を載せる。
    実行側は `actor` が自分の持ち主のときだけ受ける (`checkSiteActor`。`actor` の無い依頼 (古い Cc、AI セッション、
    `POST /v1/federation/inquiries` で `actor` を付けない呼び出し) は断る)。依頼元の拠点ごとに 1 時間 5 件まで (超えたら断る)。
    受けた・断った依頼は 1 件ずつログに残す (依頼元・キー・依頼文の文字数・判定。依頼文の本文は残さない)。
  - **本社での照合 (再レビュー 中 2)。** 本社は拠点からの依頼を中継・実行する前に、`actor` が依頼元の拠点が hello で名乗った
    持ち主に含まれるかを見る (`checkInquiryRelayActor`)。含まれない・`actor` が無い・依頼元が持ち主を名乗っていないときは、
    中継も本社での実行もせず、依頼元へ断りを返す。
  - **別アカウントで動かせるまでは受けない。** env `CONCORDIA_FEDERATION_INQUIRY_ACCEPT=1` でも、別アカウント (API キー) で `claude -p` を
    動かせる状態になるまで実行側は調査をすべて断る (`separateAccountReady` が false)。読み取り範囲の見張り (PreToolUse フック) が
    `--bare` と両立しないため。両立させる作業は別タスク。
  - **`separateAccountReady` を true にする前の条件:** (1) 読取ガードを `--bare` の別アカウント実行でも掛けられること、
    (2) 本社での照合 (依頼元の持ち主) と実行側での照合 (実行側の持ち主) が両方入っていること、(3) 依頼元ごとの件数制限と
    受付ログが動いていること、(4) 結果の伏せ字 (秘密情報・`<workspace>`) が入っていること。(2)〜(4) はこの変更で入れた。
    (1) が揃うまで true にしない。
  - 実行は Cc の one-shot 費用台帳に `kind: federation-inquiry` で記録する。

| 責務 | ファイル |
|------|---------|
| 判断 (振り分け・道具・期限・切り詰め) | `src/federation/inquiry-policy.ts` |
| 待ち合わせ (request_id → 結果、本社の中継表) | `src/federation/inquiry-broker.ts` |
| 手順 (本社 / 拠点どちらでも同じ入口) | `src/federation/inquiry-service.ts` |
| 実行 (claude -p、同時実行制御、費用記録) | `src/federation/inquiry-runner.ts` |
| フレーム | `src/federation/protocol.ts` (`inquiry-request` / `inquiry-result`) |
| 受け口 | `src/federation/hq-listener.ts` / `src/federation/site-client.ts` |
| 配線 | `src/federation/runtime.ts` (`requestInquiry` / `setInquiryRunner`)、`src/bootstrap/core.ts` |
| API | `src/api/federation.ts` (`POST /v1/federation/inquiries`) |

流れ (拠点 A → 拠点 B):

1. A の `POST /v1/federation/inquiries {target: "b"}` → A は本社へ `inquiry-request {origin: "a", target: "b"}`。
2. 本社は origin と接続元を照合し、B が有効・接続中なら中継表に記録して B へ渡す。そうでなければ理由付きの結果を A へ返す。
3. B は自分宛てなら実行し、`inquiry-result {executed_by: "b"}` を本社へ返す。本社は中継表から A を引いて返す。
4. 本社自身が宛先 (`target: "hq"`) なら本社が実行する。本社から拠点へは直接送る。

反映順: 本社と各拠点の Cc を更新するまで、その拠点への依頼は期限切れになる (既存の配備順に従う)。
人の画面 (Discord コマンド) はまだ無い。セッション・人は各拠点の loopback API を使う。

### 調査の読取境界 (SPEC-FED-INQUIRY-READ)

価値は UX-CC-W1、シナリオは UX-CC-S1、権限の不変条件は CC-INV-02。
実行側が解決した作業ディレクトリをその依頼の読取ルートとして所有し、依頼本文では変更できない。
`project` は単一名に限定し、存在・ディレクトリ種別・realpath が設定ルート内であることを確認する。
CLI の組込みツールを Read/Grep/Glob だけに限定し、MCP・追加設定・slash commands を継承しない。
git を含む Bash は外部パス・設定経由の実行を防ぐため許可しない。

各ツールの実行前に `tools/federation-inquiry-read-guard.mjs` が実経路を検証する。
Read は単一の通常ファイル、Grep/Glob は対象以下の全探索候補を検査し、範囲外・symlink/junction・
hardlink・特殊ファイル・不明な入力・読取失敗は拒否する。秘密情報を持つファイル名 (`.env*`、`.git/config`、`*.pem`・`*.key` などの鍵、
`credentials*.json` など) も拒否する。探索パターンによる親・絶対パス指定も拒否する。
探索は最大10,000エントリ、検査は8秒で打ち切って拒否し、機密パスや本文を拒否理由へ載せない。
この制約によりリンクを含む大きなルート全体の検索は拒否される。リンクのない小さなサブディレクトリを指定する。
これは実行前検査であり、同一ホストの別プロセスが検査後にファイルを差し替える競合をOSレベルで隔離するものではない。

Actio: `actio:262ba08f-20e5-4125-b2d5-4047a386c060`。
復旧は制約を外すのではなく、設定ルート・対象パス・ガードの配備を修復して新しい問い合わせを行う。
既存の結果不明時の自動再送なし・実行キュー・費用記録の所有権は変更しない。

### 実装カードの提案転送 (自己管理の拠点を実行先にする、段 8) {#SPEC-FED-SITE-PROPOSAL-TARGET}

2026-12-20 持ち主の指示に基づき、実装カード (`launch_proposals`) の実行先に「本社 PC (`hq-pc`)」に加えて
「接続中かつ持ち主が一致する拠点 (`site:<site_id>`)」を選べるようにする。
**J7 (本社からの起動を `other` として断る動き、本社からの返信・回答を拠点の個人契約セッションへ渡さない動き) は一切変えず、
本社が作った本人の券を拠点が信用する経路も作らない (CC-UL-INV-19 / CC-UL-INV-20)。**

| 責務 | ファイル |
|---|---|
| 提案転送・状態返送フレーム (`proposal-offer` / `proposal-status`、`.strict()`) | `src/federation/protocol.ts` |
| 拠点の選択可否判定・フレーム組み立て (純関数) | `src/federation/site-proposal-policy.ts` |
| 本社 listener / 拠点 client の送受信 | `src/federation/hq-listener.ts` / `site-client.ts` / `runtime.ts` |
| 連合ランタイムと `LaunchProposalsService` の配線 | `src/federation/site-proposal-wiring.ts` / `src/bootstrap/core.ts` |
| 本社側の転送遷移・拠点状態返送の適用判定 (純関数) | `src/launch-proposals/site-target-policy.ts` / `site-target-port.ts` |
| 永続スキーマ (`site_pending` / `target_site_id` / `site_proposal_id` / `hq_proposal_id`) | `src/db/launch-proposals-site-target-migration.ts` (migration 190) |
| HTTP API (`GET /v1/launch-proposals/targets`・`POST /v1/launch-proposals/:id/run`) | `src/api/launch-proposals.ts` |
| Web `/control` 実装カード UI (実行先選択・`拠点で承認待ち` 表示) | `web/src/pages/control/LaunchProposalsPanel.tsx` / `controlApi.ts` |

流れと不変条件:

1. 本社の `GET /v1/launch-proposals` と `GET /v1/launch-proposals/targets` は、本社 PC と登録済み拠点の選択可否を返す。
   `status === "active"`・現在接続中・本社と拠点の持ち主 (`owner_ids`) が一致する拠点だけを `selectable: true` とし、
   未接続・失効済み・持ち主不明・持ち主不一致は `selectable: false` と理由を返す。
2. `POST /v1/launch-proposals/:id/run` で `target: "site:<site_id>"` を指定したとき、対象拠点が選択不可なら 409 で拒否し、
   **黙って本社 PC で起動しない**。選択可能な拠点でも**本社側では券を作らず起動もせず**、提案を `site_pending`
   (拠点で承認待ち) にして `proposal-offer` (依頼の通知のみ。`ticket_id`・`owner_ticket`・`cwd`・起動指令は一切載せない) を送る。
3. 拠点は `proposal-offer` を受信しても起動せず、自分の `launch_proposals` に `source_key = "hq-proposal:<hq_proposal_id>"`、
   `state = "pending"` で冪等に積んで実装カードを出す。持ち主が**拠点の**実装カード (`POST /v1/launch-proposals/:id/run` +
   拠点の管理トークン) で実行したときだけ、拠点の `owner_tickets` に券を作って 1 回だけ起動する。
4. 拠点の提案状態 (`pending` / `approved` / `launched` / `launch_failed` / `dismissed` / `expired`) が変化したら
   `proposal-status` で本社へ返送する。本社は `target_site_id` が送信元拠点と一致する通知だけを受理して状態を更新し、
   本社の券は一切発行しない。

Actio: `actio:fa79bed0-5cc8-4bd9-9aae-13e41ff91cf0`。
復旧: 転送時に接続が切れて `launch_failed` になった場合は拠点の再接続後に再実行でき、本社 PC への無断切替や二重発券は起きない。

## イベント一覧

`federation.site.connected` / `federation.site.disconnected` (site_id, ts) を
eventBus に emit。WebUI 拠点一覧 (`/federation`) の再取得トリガ。
