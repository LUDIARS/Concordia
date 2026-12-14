# Concordia (C++ 版)

新しい役割 (サービスの Hub と、精査・配分だけをする管制) に合わせて作り直している C++ 版。
計画は [spec/plan/2026-12-14-cpp-rewrite.md](../spec/plan/2026-12-14-cpp-rewrite.md)。TS 版 (`src/`) は突き合わせの相手として残す。

## ビルドとテスト

```sh
git submodule update --init lib/lapilli
cmake -S native -B build/native -G Ninja
cmake --build build/native
ctest --test-dir build/native --output-on-failure
```

Boost のアーカイブを展開するときに文字コードで失敗する環境では、`LC_ALL=C.UTF-8` を付けて cmake を実行する。

## 起動 (確認用)

| env | 意味 |
|---|---|
| `CONCORDIA_MODE` | `solo` か `org`。既定値なし |
| `CONCORDIA_OWNER_CR_USER_ID` | solo の持ち主 (solo では必須) |
| `CONCORDIA_HOST` / `CONCORDIA_PORT` | 口の場所 (既定 `127.0.0.1:11111`)。loopback だけ |
| `CONCORDIA_HUB_CONFIG` | Hub が読むサービスの一覧 (JSON)。形は `src/hub/hub_config.hpp` |
| `CONCORDIA_DB_PATH` | 管制カードの SQLite のファイル。無ければ Hub のカードはメモリだけ。本番の入れ替えまで本番の DB を指さない |
| `CONCORDIA_EXCUBITOR_URL` | Gen5 の状態・サービスの稼働の表・Excubitor の読み口 (サービスの一覧と port) が読む Excubitor (無ければ `EXCUBITOR_URL`、既定 `http://127.0.0.1:17332`) |
| `CONCORDIA_GEN5_PROJECTS` | Gen5 の送り手を動かすプロジェクト (JSON、形は `src/gen5/project_config.hpp`)。`CONCORDIA_DB_PATH` が要る。TS 版の Concordia が同じ DB に書いている間は設定しない。連合の口も立てていれば、実装のジョブをタスク台帳へ出す。Conflux の採用 (`cf:adoption`) からは Actio にタスクを 1 件作る (採用のジョブ) |
| `CONCORDIA_ACTIO_TASK_BINDINGS` | 任意。Actio の紐付け (JSON の配列、TS 版と同じ形。形は `src/actio/binding.hpp`)。無ければ `EXCUBITOR_SERVICE_CONFIG_JSON` の `actioTaskBindings`。設定に加えて、登録簿 (`project_codes`) と Actio の `GET /api/projects/cc` (30 秒の写し) からローカルの持ち主の紐付けを見つけて足す (bearer の紐付けだけを設定したときは見つけに行かない)。Gen5 の状態の Actio の源と採用のジョブ (`CONCORDIA_DB_PATH` があるときだけ)・タスクの一覧 (`GET /v1/taskflow/overview`)・朝の棚卸し (`CONCORDIA_ACTIO_TRIAGE`) が使う。形が壊れていれば起動しない。Actio の場所は Excubitor の catalog の `actio` (`CONCORDIA_EXCUBITOR_URL`) |
| (紐付けの `tokenEnv` の名前) | bearer の紐付けのトークン。紐付けに書いた名前の env を要求のたびに読む (ログには出さない)。loopback の紐付けはトークン無し |
| `CONCORDIA_ACTIO_TRIAGE` | `1` で Actio の朝の棚卸し (TS 版と同じく 08:00 JST に一日一回。30 秒ごとに確かめ、08:00 を過ぎていてその日の分が無ければ走らせる) と確認チェックシートを動かす。整理案 (閉じる候補) は TS 版の Discord の質問の代わりに管制カード (出所 `actio-triage:<日付>`) にし、`POST /v1/control/cards/:id/answer` に「対象を cancelled にする」か「保留する」で答える (管理者・管理トークン・公開側でない loopback)。`CONCORDIA_DISCORD_ENABLED=1` なら棚卸しの要約と確認チェックシートの知らせを `discord_config` の `houkoku_channel_id` のチャンネルへ REST で一度だけ出し (メンションしない)、整理案の結果も出す。表は TS 版と同じ `actio_triage_*`・`actio_checksheet_*` (移行 181・184) で、無ければ同じ DDL で作る。`CONCORDIA_DB_PATH` と管制カードの表が要る (欠ければ起動しない)。`1`・`0` 以外は起動しない。既定は切。TS 版が同じ DB で棚卸しを走らせている間は点けない |
| `CONCORDIA_PR_FULL_SYNC_ENABLED` | `1` で GitHub の open な PR を `gh search prs --owner <owner> --state open --limit <n>` で取り込み、`pr_records` に無いものを足す (TS 版と同じ argv、シェルを通さない)。起動から 20 秒の後と、その後は決めた分ごと。`CONCORDIA_DB_PATH` が要る。`1`・`0` 以外は起動しない。既定は切 (TS 版は既定で入。TS 版と同じ表を両方が書くので、入れ替えまでは本番で点けない)。gh が無い・ログインしていなければ TS 版と同じく warn して次の回を待つ |
| `CONCORDIA_PR_SYNC_OWNER` / `CONCORDIA_PR_FULL_SYNC_MIN` / `CONCORDIA_PR_FULL_SYNC_LIMIT` | 取り込みの owner (既定 `LUDIARS`、空なら回さない)・間隔の分 (既定 15、2 分より短くしない)・件数 (既定 300、1〜1000)。数として読めない値は起動しない (TS 版は既定に戻した) |
| `CONCORDIA_PR_RECONCILE_ENABLED` / `CONCORDIA_PR_RECONCILE_MIN` | `1` で `pr_records` の open・draft の行の repo ごとに `gh pr list --repo <repo> --state all --limit 100 --json ...` を読み、状態・CI・レビュー・差分の数・マージ時刻を写す (TS 版と同じ写し方)。起動から 15 秒の後と、その後は決めた分ごと (既定 10、2 分より短くしない)。`CONCORDIA_DB_PATH` が要る。`1`・`0` 以外と数でない分は起動しない。既定は切 |
| `CONCORDIA_DISCORD_PR_QUEUE_REFRESH_MIN` | 1 以上で、`discord_config` の `pr_queue_channel_id` のチャンネルの PR キューの投稿を起動の 1 秒後・この分ごと・取り込みと同期で行が変わったときに書き直す (`pr_queue_status_message_id` の投稿を編集し、消えていれば出し直す。メンションしない)。`CONCORDIA_DISCORD_ENABLED=1` と `CONCORDIA_DB_PATH` が要る (無ければ使わない)。チャンネルは作らない。空・0 以下は切、数でなければ起動しない |
| `CONCORDIA_GEN5_MODE` / `CONFLUX_URL` / `CONFLUX_HOOK_TOKEN` | 任意。Gen5 の Conflux の宛先 (TS 版と同じ読み方。`CONCORDIA_GEN5_MODE` は `CONCORDIA_MODE` と同じ値でないと起動しない)。C++ 版にはまだ Conflux を呼ぶジョブが無いので、どれかがあるときだけ `CONCORDIA_GEN5_PROJECTS` の起動時に確かめ、組織モードで `CONFLUX_URL` と `CONFLUX_HOOK_TOKEN` が揃わない・トークン無しの `CONFLUX_URL` が loopback の http でない、などなら起動しない |
| `CONCORDIA_CONFLUX_INTEGRATIONS` | 任意。Revisor の local PR と Conflux の決定の紐付け (JSON の配列、TS 版と同じ形 `{prId, projectCode, repository, decisionId, commit}`)。紐付けた PR がマージされたら Conflux の `POST /api/hooks/integration` へ一度だけ知らせる (`conflux_hook_outbox`、失敗は間を空けて送り直す)。宛先は `CONFLUX_URL` + `CONFLUX_HOOK_TOKEN` (両方が要る)。形が壊れていれば起動しない |
| `CONCORDIA_MERGE_PLAYTEST_RETURN` | 任意。マージ後の再試遊を受け付けるプロジェクト (JSON、`{"<code>": {"platforms": [...], "agent": "ingenium", "build": false}}`)。Revisor のマージを観測して `merge_playtest_returns` に受付を書き、Gen5 の送り手 (`CONCORDIA_GEN5_PROJECTS`) に渡す。C++ 版は Muse・Dots への指令を出さないので `agent` は `ingenium` だけ (他は起動しない)、`build: true` は `build_rejected` (`build_not_enabled`) と記録する。表は TS 版と同じ DDL (移行 152・153) で、無ければ作り、あれば列を確かめる。`CONCORDIA_DB_PATH` が要る。どちらかの env があるときだけ 2 秒ごとの巡回 (マージの読み直しは 60 秒ごと) を回す。TS 版が同じ DB で観測している間は設定しない |
| `CONCORDIA_REVISOR_POLL_FALLBACK` | `1` で、Revisor が `POST /v1/revisor/notices` を送れるようになるまでの代わりに、60 秒ごとに local PR の要約を読み直し、終局 (マージ・失敗・要対応) の変わり目を Revisor の終局の知らせと同じ本文で Gen5 の送り手へ渡す (マージなら観測もすぐ回す)。初回は今の状態を覚えるだけ。`CONCORDIA_GEN5_PROJECTS` が要る。`1`・`0` 以外は起動しない。既定は切 |
| `CONCORDIA_WORKFLOW_TEST_ENABLED` | `1` で動作確認とテストの宣言 (P7f) の書く側を点ける: `POST /v1/testing/claim`・`POST /v1/testing/release`・`POST /v1/confirm/{start|ok|ng}`、develop へのマージの取り込み (`CONCORDIA_PR_RECONCILE_ENABLED=1` の同期が develop へのマージを見たときに `confirm_runs` へ確認待ちを積み、Actio に確認のタスクを作る)、60 秒ごとの見回り (1 時間を過ぎた宣言を外し、管制カードの出所「確認待ち」(`confirm-pending`) と宣言の衝突 (`testing-conflict:<service>`) を写し直す)、宣言がぶつかったときの Discord の管制チャンネルへの知らせ (`CONCORDIA_DISCORD_ENABLED=1` のとき)、Discord の /confirm (`CONCORDIA_DISCORD_GATEWAY=1` のとき)。`GET /v1/testing`・`GET /v1/confirm` は切でも読める (書く口は TS 版と同じ 409 `workflow_disabled`)。`CONCORDIA_DB_PATH` が要る (欠ければ起動しない)。表は TS 版と同じ `confirm_runs`・`service_test_claims` で、無ければ同じ DDL で作り、あればもう一度列を確かめる。サービスの停止・起動は Excubitor (`CONCORDIA_EXCUBITOR_URL`) 経由だけで、main 系と develop 系のクローンは作業の根 (下の `CONCORDIA_WORKSPACE_ROOT` など) の `<Repo>`・`develop/<Repo>`。`1`・`0` 以外は起動しない。既定は切 (TS 版は既定で入。TS 版が同じ DB で確認を回している間は点けない) |
| `CONCORDIA_DEPLOY_NOTICES` | `1` で配備とリリースの知らせ (P7g) を点ける: `POST /v1/events/service-deployed`・`POST /v1/events/release-published`・`POST /v1/events/package-updates` (Excubitor から。鍵は `x-excubitor-token` で、`discord_config` の `excubitor_dispatch_token` と一致したときだけ。鍵が無ければ公開側でない loopback だけ)、起動の 15 秒後の自分の配備の知らせ (作業場所の `git rev-parse --short=12 HEAD` と `package.json` の version)、動作確認の OK / NG の結果の投稿。宛先は TS 版と同じ `discord_config` の `deploy_notify_channel_id`・`release_notify_channel_id` (secret-box の値も読む) と、名前付き webhook (`discord_config`・`slack_config` の `deploy_webhook_url_enc`)。Discord への投稿は `CONCORDIA_DISCORD_TOKEN` の REST。台帳は TS 版と同じ `service_deployment_ledger`・`release_notice_ledger`・`package_update_ledger`・`project_notice_ledger` で同じ知らせを 2 度出さない。`1`・`0` 以外と、`1` で `CONCORDIA_DB_PATH` が無いときは起動しない。既定は切 (TS 版は既定で入。同じ台帳とチャンネルを両方が使うので P10 まで本番で点けない)。切なら 3 つの口は 503 `deploy_notices_disabled` |
| `CONCORDIA_CHECKOUT_DEPLOY` | `1` で Revisor の checkout_published の知らせ (`POST /v1/revisor/notices`) を受けたとき、そのリポジトリのサービス (Excubitor のサービスの cwd の名前で引く) をビルドし、Excubitor 経由で再起動する。作業中はテストの宣言 (`concordia:checkout-deploy`) を取り、他の宣言があれば見送る。同じ知らせ (repo@sha か repo@pr-N) は 10 分のあいだ 1 度だけ。結果は `discord_config` の `system_channel_id` へ 1 通 (対応するサービスが無い・クローンが無いなど静かな見送りはログだけ)。`1`・`0` 以外と、`1` で `CONCORDIA_DB_PATH` が無いときは起動しない。既定は切 (TS 版は既定で入。同じサービスを両方が再起動するので P10 まで本番で点けない) |
| `CONCORDIA_WORKSPACE_ROOT` / `CONCORDIA_WORKSPACE_ROOTS` / `LUDIARS_ROOT` | 直指定の提出 (`POST /v1/prs/local/direct`) とチェックアウトの錠が許す作業の根 (TS 版と同じ読み方。`schema_meta` の `admin.workspace_roots` (無ければ `admin.workspace_root`) があればそちらが先、`ROOTS` は `;` 区切り) |
| `CONCORDIA_DISCORD_ENABLED` | `1` で管制カードの催促を Discord の管制チャンネルへ出す (REST。Gateway は下の `CONCORDIA_DISCORD_GATEWAY`)。`CONCORDIA_DISCORD_TOKEN` (Bot のトークン) と `CONCORDIA_DISCORD_CONTROL_CHANNEL_ID` と `CONCORDIA_DB_PATH` が要る。持ち主の付いたカードは出さない。`CONCORDIA_DISCORD_API_BASE` はテスト用 (https か http://127.0.0.1:<port> だけ) |
| `CONCORDIA_DISCORD_STATUS_CHANNEL_ID` | 任意。`CONCORDIA_DISCORD_ENABLED=1` のとき、Excubitor の観測からサービスの稼働の表をこのチャンネルの投稿に 1 分ごとに書き換える (通知を鳴らさない・メンションしない)。台帳は `discord_config` 表 (TS 版と同じキー)。Excubitor の場所は `CONCORDIA_EXCUBITOR_URL` |
| `CONCORDIA_DISCORD_GATEWAY` | `1` で Discord の Gateway に繋ぎ、slash コマンド (/budget・/stat・/projects・/project-code list・/prs・/rv-prs・/ex-run・/ex-reboot、`CONCORDIA_WORKFLOW_TEST_ENABLED=1` なら /confirm も) に答える。/ex-run と /ex-reboot は TS 版と同じく kill_switch の門を通る持ち主 (`CONCORDIA_OWNER_DISCORD_IDS`) だけが使え、Excubitor へサービスの起動・再起動を頼む。/prs と /rv-prs は TS 版と同じく先に「考え中」を返してから答えを出す (本人にだけ見せ、メンションしない)。`CONCORDIA_DISCORD_ENABLED=1` と `CONCORDIA_DISCORD_GUILD_ID` (答えるギルド。外からは断る) が要る。TS 版と同じ Bot で両方が繋ぐと同じ操作を両方が受けるので、入れ替えまでは本番で点けない |
| `CONCORDIA_DISCORD_REGISTER_COMMANDS` | `1` で READY の後にギルドのコマンドを C++ 版のもので置き換える (TS 版のコマンドは消える)。`CONCORDIA_DISCORD_GATEWAY=1` が要る |
| `CONCORDIA_DISCORD_GATEWAY_URL` | テスト用。wss か ws://127.0.0.1:<port> だけ |
| `CONCORDIA_LINE_WEBHOOK` | `1` で LINE の中継 (`POST /hooks/line/:channel`・`POST /hooks/line/:channel/push/:service`、SSO を通さない) と管理の口 `/v1/admin/line-webhook` を立てる。`CONCORDIA_DB_PATH` と鍵 (`CONCORDIA_SECRET_KEY` か `concordia.secret.key`) が要る (欠ければ起動しない)。サービスの登録・秘密値は TS 版と同じ `schema_meta` のキー、紐付けは `line_talk_links`。TS 版が同じ DB で受けている間は点けない |
| `CONCORDIA_LINE_API_BASE` | テスト用。LINE の API の場所 (https か http://127.0.0.1:<port> だけ、既定 `https://api.line.me`) |
| `CONCORDIA_DISCORD_CHAT_RELAY` | `1` で Discord のチャットの中継 (登録チャンネルの人の発言とお知らせのチャンネルの webhook・bot の投稿を外のサービスへ転送し、返事を元の投稿への返信として出す。お知らせへの答えの `linePush` は LINE の紐付けへ push する) と管理の口 `/v1/admin/discord-chat-relay` を立てる。`CONCORDIA_DISCORD_GATEWAY=1`・`CONCORDIA_DISCORD_GUILD_ID`・`CONCORDIA_DB_PATH`・鍵 (`CONCORDIA_SECRET_KEY` か `concordia.secret.key`) が要る (欠ければ起動しない)。Gateway の intents に GUILD_MESSAGES と MESSAGE_CONTENT (特権) を足すので、Developer Portal で Message Content Intent を許していない Bot では Gateway ごと止まる (4014)。target の登録は TS 版と同じ `schema_meta` の `services.discord_chat_relay_targets`、中継トークンは `discord_chat_relay.<target>.relay_token`。TS 版が同じ Bot で繋いでいる間は点けない |
| `CONCORDIA_WEB_PUSH` | `1` で Web Push を立てる (購読の口 `/v1/push/...` と、共有の管制カードが開いたとき・催促のときの知らせ)。`CONCORDIA_DB_PATH` が要る (欠ければ起動しない)。表は TS 版と同じ `web_push_config`・`web_push_subscriptions`、VAPID の鍵は `web_push_config` の `vapid_public_key`・`vapid_private_key` (TS 版と同じ平文の base64url。無ければ作り、読めない値なら起動しない)。持ち主の付いたカードは送らない (購読が利用者に結び付いていないため)。Discord の催促も点けていれば、記録は Discord の結果のままで Web Push は同じ予定に 1 回だけ並べて出す |
| `CONCORDIA_WEB_PUSH_SUBJECT` | 任意。VAPID の連絡先 (mailto: か https:、既定は TS 版と同じ `mailto:concordia@localhost`) |
| `CONCORDIA_WEB_PUSH_TEST_ENDPOINT_BASE` | テスト用。`http://127.0.0.1:<port>` の下の押し出し先を購読・送信で許す (本番では設定しない。本番は https の公開の名前だけで、接続先も公開のアドレスだけ) |
| `CONCORDIA_SLACK_ENABLED` | `1` で Slack を点け、管制カードの催促の写しを Hub のチャンネルへ出す (`chat.postMessage`。持ち主の付いたカードは出さない。本文は呼び出しを無効にし、mrkdwn・名前の解決・リンクの展開を切る)。`CONCORDIA_DB_PATH` が要る。Bot のトークンと Hub のチャンネルは TS 版と同じく `slack_config` の `bot_token_enc`・`channel_id` (secret-box で暗号化、平文の古い値も読む) が優先で、無ければ `CONCORDIA_SLACK_BOT_TOKEN`・`CONCORDIA_SLACK_CHANNEL_ID`。`slack_config` の `enabled` が `0` なら点けない。暗号化した値を読むときは鍵 (`CONCORDIA_SECRET_KEY` か `concordia.secret.key`) が要る。足りない・形が違う・復号できない値があれば起動しない。催促の記録は Discord を点けていれば Discord の結果のまま (Slack は同じ予定に 1 回だけの写し)、Discord が無ければ Slack が送れたとき `slack` で記録する |
| `CONCORDIA_SLACK_SOCKET_MODE` | `1` で Slack の Socket Mode に繋ぎ、`/concordia` (と `/co-<sub>`) の stat / prs / help に本人にだけ見える答えを返す (`prs` は TS 版と同じく `GET /v1/prs/digest` の Markdown)。`CONCORDIA_SLACK_ENABLED=1` と app-level token (`slack_config.app_token_enc` か `CONCORDIA_SLACK_APP_TOKEN`、`xapp-`) が要る。Bot のワークスペース (`auth.test`) と Hub のチャンネルの外からは断る。TS 版と同じアプリで両方が繋ぐと slash がどちらかに配られるので、入れ替えまでは本番で点けない |
| `CONCORDIA_SLACK_API_BASE` | テスト用。Slack の Web API の場所 (`http://127.0.0.1:<port>` だけ、既定 `https://slack.com/api`)。これを置いたときだけ Socket Mode の URL に `ws://127.0.0.1` を受ける (本番は `wss://*.slack.com` だけ) |
| `CONCORDIA_NEXUS_OWNERS` | Nexus の拠点と Cernere の利用者の対応 (`拠点ID=利用者ID` をカンマ区切り)。観測とカードの持ち主になる。対応が無い拠点のものは管理者だけが見る |
| `CONCORDIA_FEDERATION_LISTEN` | `1` で連合の口 (タスクの配分だけ、WebSocket `/federation/ws`) を立てる。org だけ。`CONCORDIA_DB_PATH` と鍵が要る |
| `CONCORDIA_FEDERATION_LISTEN_PORT` / `_HOST` | 口の場所。ポートは必須 (既定のポートは無い)、ホストの既定は `127.0.0.1` |
| `CONCORDIA_FEDERATION_ALLOW_ANY_REMOTE` | `1` で接続元の制限 (loopback / tailnet) を外す。TLS の前段が外から繋ぐ構成だけ |
| `CONCORDIA_FEDERATION_DEDICATED_RUNNERS` | 組織の専用ランナーとして扱う拠点 ID (カンマ区切り)。ここに無い拠点は専用を名乗っても個人の扱い |
| `CONCORDIA_SECRET_KEY` | 拠点のトークン・LINE の秘密値・Discord のチャットの中継トークン・Revisor の workflow token (`revisor_config`) を復号する鍵 (TS 版と同じ)。無ければ作業場所の `concordia.secret.key`。C++ 版は鍵を作らない |
| `CONCORDIA_WEB_PUBLIC_HOST` | 公開ホスト名 (Cloudflare Tunnel の先)。あれば公開側の要求を Cernere の SSO で判定し、組織の owner / admin だけ通す。`CERNERE_URL`・`CONCORDIA_CERNERE_PROJECT_KEY`・`CONCORDIA_CERNERE_CLIENT_ID`・`CONCORDIA_CERNERE_CLIENT_SECRET` が要る (欠ければ起動しない) |
| `CONCORDIA_ADMIN_TOKEN` | 管理トークン。ヘッダー `x-concordia-admin-token` が一致した要求だけ管理者として見る (owner 付きの要件・タスク台帳)。起動時に env から消す |
| `CONCORDIA_DB_CREATE` | `1` のときだけ、無い DB のファイルを作る (打ち間違いで空の DB を作らないため) |

本番の Concordia と同じポートを使うので、並べて動かすときは `CONCORDIA_PORT` を変える。本番の入れ替えは人の指示を待つ。

## 口 (P1 まで)

- `GET /v1/health`
- `GET /v1/hub/services`
- `POST /v1/hub/notify` (`x-hub-token` が要る)
- `GET /v1/control/cards?state=open|closed|all|discarded` (読むだけ。TS 版と同じ形。DB が無ければ 503)
- `GET /v1/gen5/projects/:code/status` (Gen5 の 8 ステップの状態・サービス・Actio のタスク。TS 版と同じ形。`CONCORDIA_DB_PATH` が無いと 503 `gen5_unavailable`。Actio のタスクは P4 まで `actio_unavailable` のエラーで返る。混んだら 503 `busy`)
- `GET /v1/staff[?platform=discord|slack]`・`POST /v1/staff`・`PATCH|DELETE /v1/staff/:platform/:userId` (社員名簿。TS 版と同じ形。更新は `x-concordia-admin-token` が `CONCORDIA_ADMIN_TOKEN` と一致したときだけ。`CONCORDIA_DB_PATH` が無いと 503 `staff_unavailable`)
- `GET /v1/federation`・`POST /v1/federation/sites`・`POST /v1/federation/sites/:id/revoke` (連合の拠点の登録簿。TS 版と同じ形。一覧は管理者か公開側でない loopback、登録と失効は `x-concordia-admin-token` が一致したときだけ。トークンの平文は登録の応答だけ。連合の口を立てていないと 503 `federation_unavailable`。担当 guild・Villa PC・担当プロジェクト・設定の再配布・調査・拠点ロール・口の設定の API は Nexus 側か env なので 404)
- `POST /v1/nexus/observations`・`POST /v1/nexus/cards`・`GET /v1/nexus/observations` (Nexus からの走行の観測と、人の判断が要るカード。形は `spec/feature/nexus-cc-intake.md`。送るときは `x-concordia-site-id` と拠点のトークンの Bearer で名乗り、loopback か tailnet からだけ。観測はメモリだけ、カードは管制カードへ写す。見る口は管理者なら全拠点、持ち主なら自分の拠点だけ)
- `POST /v1/control/cards/:id/answer`・`GET /v1/nexus/answers`・`POST /v1/nexus/answers/ack` (Nexus のカードへの持ち主の回答。持ち主本人が SSO で答え、Nexus が拠点のトークンで取りに来て受け取った印を付ける。Cc は Nexus の AI を起動しない。表 `nexus_card_answers`)
- `POST /hooks/line/:channel`・`POST /hooks/line/:channel/push/:service` (LINE の中継。`CONCORDIA_LINE_WEBHOOK=1` のときだけ。Access を通さず、署名 (`X-Line-Signature`) と push トークンで確かめる。形と不変条件は `spec/feature/line-webhook-relay.md`。応答は `cache-control: no-store`)
- `/v1/admin/line-webhook/...` (チャネル・サービス・紐付けの管理。TS 版と同じ形。読むのは管理者か公開側でない loopback、書くのは `x-concordia-admin-token` が一致したときだけ。立てていないと 503 `line_webhook_unavailable`)
- `GET /v1/push/vapid-public-key`・`POST|DELETE /v1/push/subscriptions` (Web Push の購読。TS 版と同じ形・同じ守り: 書き込みは `Content-Type: application/json` でなければ 415、`Sec-Fetch-Site` が same-origin 以外なら 403、入力の誤りは 400 で `error` は ZodError の message。解除はその `client_id` の購読だけ。立てていないと 503 `web_push_unavailable`。届く中身は `{title, body, tag, cardId}`)
- `GET /v1/admin/discord-chat-relay/targets`・`PUT|DELETE /v1/admin/discord-chat-relay/targets/:target/secrets/relay_token` (Discord のチャットの中継の target の一覧と中継トークンの設定。TS 版と同じ形で、値は応答に含めず `relay_token_set` だけ返す。読むのは管理者か公開側でない loopback、書くのは `x-concordia-admin-token` が一致したときだけ。立てていないと 503 `discord_chat_relay_unavailable`)
- `GET /v1/project-codes`・`GET /v1/project-codes/admin`・`GET /v1/project-codes/:code/origin` (project code の登録簿を読む。TS 版と同じ形。表は TS 版と同じ `project_codes`・`project_code_renames` で、無ければ作る。admin の teams・subsidiaries は P9 まで空、`revisor_available` は false。書き込み (登録・変更・削除) は P8 まで無く 405。`CONCORDIA_DB_PATH` が無いと 503 `project_codes_unavailable`)
- `GET /v1/prs[?repo=&author=]`・`GET /v1/prs/digest`・`GET /v1/prs/list[?state=&repo=&author=&limit=]` (GitHub PR のキュー・Markdown・`pr_records` の行。TS 版と同じ形。表は TS 版と同じ `pr_records` (移行 41・42) で、無ければ同じ DDL で作り、あれば列を確かめる。DB が無ければ 503 `pr_records_unavailable`)
- `GET /v1/prs/revisor`・`GET /v1/prs/revisor/digest[?repository=owner/repo]` (Revisor の local PR の一覧と Markdown。TS 版と同じ形。Revisor の場所は Excubitor の `revisor`。止まっていても 200 で `error` に理由を入れる。repository が owner/repo でなければ 400 `repository_invalid`。作業の列で答える)
- `GET /v1/admin/revisor/config` (Revisor の workflow token が設定済みか。値は返さない。表は TS 版と同じ `revisor_config` (移行 47)。暗号化した値があるのに鍵が無ければ 503 `secret_key_unavailable`)。PR の口の GET 以外 (local PR の提出・マージ・取り下げ・token の保存) は P7e まで 405 `method_not_allowed`。守りは TS 版と同じく入口だけ
- `GET /v1/taskflow/overview[?project=<code>]` (Actio のタスクの一覧。TS 版と同じ形で、写しを返して裏で読み直す。セッション・委託・PR・実行の欄は null と `not_started`。応答は `cache-control: no-store`。読めなければ `taskflow_actio_unavailable_or_invalid_scope`)
- `GET /v1/admin/taskflow-triage[?date=YYYY-MM-DD]`・`POST /v1/admin/taskflow-triage/run` (棚卸しの記録と手動の実行。`CONCORDIA_ACTIO_TRIAGE=1` のときだけ動き、切なら GET は 404・run は 409。TS 版と同じく守りは入口だけ)
- `GET /v1/admin/taskflow-confirmations`・`GET|POST /v1/admin/taskflow-confirmations/:date/projects/:project` (確認チェックシート。TS 版と同じ形・同じ守り: 管理者の SSO の人か公開側でない loopback (転送のヘッダが無く Host が localhost・127.0.0.1・[::1]) だけ、書き込みは `Sec-Fetch-Site: same-origin` と同じ Origin・`Content-Type: application/json`・128KiB まで。結果は Actio のタスクの本文に書き足す)
- `POST /v1/prs/local/:id/merge`・`POST /v1/prs/local/:id/close` (local PR のマージと取り下げ。TS 版と同じ形。要求者は管理トークンか、持ち主の SSO (solo は持ち主本人、org は管理の役割) で同じ出所の要求だけ。それ以外は 403 `merge_authorizer_unknown` / `close_authorizer_unknown`、持ち主でない SSO は 403 `merge_not_authorized` / `close_not_authorized`。対象のリポジトリが登録簿 (`project_codes` の `repo_origin`) か `team_repos` に無ければ 403 `merge_project_scope_denied`。Revisor へは `revisor_config` の workflow token を Bearer で付ける (記録に出さない))
- `POST /v1/prs/local/direct` (repo_path とブランチを直に指定した提出。TS 版と同じ検証と答え。workspace roots の中の git リポジトリだけ。DDD・テスト必須のプロジェクトはソースの変更があれば `code_acceptance_incomplete` で止める。`fast_lane: true` は 503 `local_pr_fast_lane_unavailable`)・`POST /v1/prs/local`・`POST /v1/prs/local/:id/fast-lane` (セッションの提出と昇格。C++ 版はセッションを持たないので 503)
- `POST /v1/revisor/notices` (C++ 版だけの口。Revisor の終局と checkout の公開の知らせ。`x-hub-token` は Hub の設定の `revisor` の鍵。本文 `{text, ts?}`、受ければ 202 `{accepted, checkout_published}`。鍵が無い・違えば 401)
- `GET /v1/checkouts/lock?repo_path=&branch=&repo_origin=` (チェックアウトの錠。TS 版と同じ形。持ち主はテストの宣言 `service_test_claims` だけで、表が無ければ 503 `claims_unavailable`)・`GET /v1/service-versions?service=...|cwd=...` (サービスの版。Revisor の `GET /v1/service-versions` を写す。TS 版と同じ形)
- `POST /v1/events/service-deployed`・`POST /v1/events/release-published`・`POST /v1/events/package-updates` (Excubitor からの配備・リリース・パッケージ更新の知らせ。TS 版と同じ本文と答え: 初回 202、同じ知らせは 200 `{duplicate:true}`、鍵が違えば 401、本文が違えば 400。`CONCORDIA_DEPLOY_NOTICES=1` のときだけで、切なら 503。POST 以外は 405)
