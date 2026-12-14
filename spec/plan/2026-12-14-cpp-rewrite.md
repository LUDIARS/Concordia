# Concordia の C++ 化 (新しい役割に合わせて)

- 状態: LLM が作成した計画 (draft)。人間の承認はまだない。
- 依頼: 「Cc機能が変わるのでそれでC++化して / Nexusにある分は機能的に消して良い / しばらく新しいブランチで」(2026-12-14)
- ブランチ: `feat/cpp-rewrite`。main へのマージ、本番の入れ替え、TS 版の削除は人の指示を待つ。
- 元になる決定: [Cc の役割と運用モード](2026-12-14-operating-modes.md)、[Nexus への切り出し](2026-12-14-nexus-split.md)、[精査と配分だけ](2026-12-09-hq-review-and-distribution-only.md)、[Hub の状態の口](../design/hub-status.md)

## 1. 残すもの / 消すもの

- 残す (C++ に移す): Hub (各サービスの `GET /v1/hub/status` と Excubitor の死活)、管制カード、タスクの精査と配分、Nexus とのつなぎ、動作モード (solo / org)、認証 (Cernere)、通知の経路 (Discord / Slack / LINE / Web Push)、Gen5 の進行、Revisor・deploy の連携、組織の機能。
- 消す (Nexus にあるもの): セッションの起動 (Lictor 経由)、stampede・auto-loop、個人の使用量の読み取り、`claude -p` / `codex exec` の単発起動、dots / Muse の取り込み、MCP。Cc は solo でも LLM のセッションを起動しない。
- 消す (LLM を呼ぶもの): 組織の鍵で LLM を使う作業は、組織の専用ランナー (Cc とは別のプロセス) に置く。C++ 版の Cc には入れない。

## 2. 段階

| 段階 | 中身 | 状態 |
|---|---|---|
| P0 | 骨格 (CMake・Lapilli)、動作モードの検査 (CC-MODE-INV-01〜04)、`GET /v1/health` | 済 |
| P1 | Hub: hub-status v1 の型の検査、表示の状態 (unreachable / stale)、attention → カードの開け閉め、owner の絞り込み、`POST /v1/hub/notify` の間引き、読み取りの繰り返し。Excubitor の死活の表 (TS 版 service-status の写し) | 済 |
| P2 | 管制カードを DB (SQLite) に保存し、Hub の開け閉めをつなぐ。起動のとき DB の開いたカードを覚え直す。`GET /v1/control/cards` (読むだけ) | 済 (捌き・催促・dots への指令は P7) |
| P3 | Gen5 の進行。P3a: 判定 (8 ステップ・周回・審査の判定・キー) と状態の読み取り `GET /v1/gen5/projects/:code/status`。P3b: 源の読み取り (変更列・受付台帳・Excubitor・Actio)。P3c: 進める側 (段階と周回の記録、ジョブ)。TS 版の Gen5 は管制カードを作らないので、カードは P3 に入れない | 済 (12-14)。ジョブを走らせる手は P4 |
| P4 | 配分: `/federation/ws` v1、assignment / result / result-ack、lease、Actio からの取り込み、Nexus の観測とカード、管理者だけの使用量 | P4a・P4b・P4c 済 (12-14): 配る判断・フレーム・台帳、拠点とつなぐ口 (`/federation/ws`)、`/v1/federation/tasks`、Gen5 の実装のジョブを台帳へ出す手。Nexus #2 の nexus-runner と手元で 1 件配って結果が戻ることを確かめた (組織キーで。決定 24 の後は Nexus 側が個人契約を受けるまで配られない)。配るタスクは個人契約 (決定 24、12-14)。拠点の登録簿の口 (`/v1/federation`) も済 (決定 25)。Nexus の観測とカードの受け口 (`/v1/nexus`) も済 (決定 26、Nexus 側の送り手はまだ無い)。カードへの持ち主の回答を置き、Nexus が取りに来る口も済 (決定 27)。提案・採用・再試遊のジョブと管理者だけの使用量は続き |
| P5 | 人の認証 (Cernere)。それまで `GET /v1/hub/services` の見る人は「誰でもない人」(owner 付きは見えない) | P5a 済 (12-14): 公開ホストの入口 (Cernere SSO)・管理トークン・要求ごとの見る人。手元の偽の Cernere とつないで 401 / 403 / 503 / Cookie の発行と消去を確かめた。P5b 済 (12-14): 社員名簿 (`staff_members`)・役職と操作の表・持ち主の判定 (env だけ)・本社の名簿・`/v1/staff` (更新は管理トークン)。入力の検査の文言は TS 版の zod v3 と同じことを確かめた。設定の管理の口 (`/v1/admin/settings` など) は残す機能が決まってから |
| P6 | 通知の経路 (Discord は Beast の WebSocket、Slack Socket Mode、LINE、Web Push) | 残す・消すの洗い出しと順番は決定 28。P6a 済 (12-14): 管制カードの催促を Discord の管制チャンネルへ REST で出す (持ち主の付いたカードは出さない)。P6b〜P6f は続き |
| P7 | 残りの本体 | 未 |
| P8 | Web UI (`web/dist`) をそのまま配る | 未 |
| P9 | 組織の機能 | 未 |
| P10 | 本番の入れ替え・TS 版の削除 | 人の指示を待つ |

## 3. 突き合わせ

- 純関数は、TS 版のテスト (`*.test.ts`) の場合を C++ のテストに写す (P1 では `src/service-status/policy.test.ts`・`client.test.ts`)。
- 入れ替えの前に、Node 版で入力と期待値を JSON に書き出し、C++ のテストで読む (Excubitor・Canalis と同じやり方)。置き場所は `native/parity/fixtures/`。

## 4. 判断 (推奨を置いて進めている)

1. Cc は solo でもセッションを起動しない (推奨)。
2. 組織の鍵で LLM を使う作業は組織の専用ランナーへ。C++ 版の Cc には入れない (推奨)。
3. DB は当面 SQLite のまま。Postgres への移行は別に進める (推奨)。
4. Discord / Slack は C++ で持つ (推奨)。
5. セッションの一覧は Nexus の観測から作る (推奨)。
6. Nexus とのつなぎは新しい env 名で持つ。`CONCORDIA_FEDERATION_*` は solo では今まで通り拒む (CC-MODE-INV-03)。
7. React の Web UI は変えない (推奨)。
8. `POST /v1/hub/notify` は、そのサービスの `x-hub-token` が合うときだけ受ける。鍵のないサービスの合図は受けない (hub-status §5 の「サービスごとの鍵 1 本」をこの口にも使う)。
9. 1 回の応答の中で `attention` の `id` が重なったら、型に合わないもの (unreachable) として扱う。
10. C++ 版は TS 版と同じ SQLite のファイルの `control_cards` を使う。TS 版の移行の台帳は回さず、表が無ければ同じ形で作り、あれば要る列を確かめる (足りなければ起動しない)。持ち主の列 `owner_user_id` だけを足す (TS 版はこの列を読まない)。本番の入れ替え (P10) まで、本番の DB は指さない。
11. Hub のカードの種類は、`human_judgment` を判断カード、`human_action` と `failure` を作業カードにする。要旨は `title` を TS 版と同じ詰め方で 300 字まで。
12. 再起動しても閉じ損ねないように、起動のとき DB に開いたまま残る Hub のカードを覚え直す (見えない回数は 0 から数え直す)。設定から消えたサービスのカードは起動のときに閉じる (`service_removed`)。
13. Gen5 のうち Cc が LLM を起動する部分 (Calliope の skills、実装の起動、再試遊の起動、mode の personal 起動) は C++ 版に作らない。進める側は記録・ジョブ・カードまでにし、起動は Nexus / 組織の runner への配分 (P4) に渡す。
14. プロジェクトコードの大小を無視した照合は ASCII だけで比べる (TS 版は toLowerCase)。登録コードは ASCII の前提。
15. `/v1/gen5/...` は外の源を読むので、P3b で HTTP の I/O の糸から外して別の糸で答える。源をつなぐまで (P3a の今) は `503 gen5_unavailable` を返す (TS 版には無い状態)。
16. P3b の源: 変更列と受付台帳は Hub と別の読み取り専用の接続で読む。`project_codes` の表が無ければ登録 0 件、変更列の表が無ければ `signals_unavailable` (空の成功にしない)。Excubitor は `CONCORDIA_EXCUBITOR_URL` → `EXCUBITOR_URL` → `http://127.0.0.1:17332` の順。Actio の読み取りは運び口ができる P4 まで `actio_unavailable` を返す。
17. `/v1/gen5/` は 2 本の糸と 16 件の待ち行列で答え、満ちたら `503 busy` (`retry-after: 1`) を返す。ほかの口は I/O の糸で答える。
18. P3c の送り手: 段階と周回、改善提案、Revisor への提出と終局の記録を TS 版と同じキーで変更列に積み、同じキーでジョブ (proposal / adoption / implement / replay) を作る。ジョブを走らせる手は P3c では無く、P4 の配分と Actio の運び口で足すまでジョブは pending のまま残る。Calliope の提案・実装のセッション・再試遊の起動は Cc ではしない (決定 13)。変更列は起動したときの最後の seq から間隔ごとに読む (TS 版の購読と同じく、起動前の記録は拾わない)。マージ戻りと Revisor の提出の入口は作ったが、呼ぶ受付は移す段 (P7) まで無い。`CONCORDIA_GEN5_PROJECTS` があり `CONCORDIA_DB_PATH` があるときだけ動き、設定が不正なら起動しない。書き込みは一方からなので、TS 版の Concordia が同じ DB に書いている間は設定しない。`management_events` と `gen5_jobs` の表は無ければ TS 版と同じ形で作り、あれば列を確かめる (決定 10 と同じ)。
19. P4a の配分: SPEC-FED-TASK-ASSIGN を、まだマージされていない Concordia PR #5 / #7 (head 0b3b1766 / 8c872270) の TS 版どおりに C++ へ移した (配る判断 `federation/task_policy`、v1 のフレーム `federation/protocol`、台帳 `federation/task_ledger`)。フレームは hello / welcome / error とタスクの 7 つ (task-claim / task-assign / task-heartbeat / task-lease / task-verdict / task-result / task-result-ack) と退いた usage-report だけを受け、TS の連携にあった event / ingress / egress / inquiry / mirror / config / activity-report は Nexus 側の役割なので unknown_type で返す。契約は決定 24 で個人契約を足した (当初は TS 版どおり組織キーだけ)。Lapilli::net に WebSocket が無いので、`/federation/ws` は Concordia の native で Boost.Beast の websocket を使って作り、他でも要るようになったら Lapilli へ移す。PR #5 / #7 には手を入れない。
20. P4b の口: `/federation/ws` を Boost.Beast の WebSocket で Concordia の native に置いた (`federation/listener`)。/v1 とは別のポートで、`CONCORDIA_FEDERATION_LISTEN=1` と `CONCORDIA_FEDERATION_LISTEN_PORT` があり、org のときだけ立つ (solo は動作モードの検査で止まる)。TS 版の口の設定画面 (DB) は読まず env だけ。守りは TS 版と同じ (接続元は loopback か tailnet、hello は 10 秒以内、認証前 8KB・認証後 64KB、hello 待ちは全体 64・接続元ごとに 4、認証の失敗が 1 分に 5 回で切る、同じ拠点の新しい接続が古いのを置き換える)。拠点のトークンは TS 版の登録簿 `federation_sites` を同じ DB から読み、TS 版と同じ鍵 (`CONCORDIA_SECRET_KEY` か `concordia.secret.key`) で復号して照合する。C++ 版は鍵を作らない (別の鍵で書き合うと既存の暗号文を失う)。拠点の登録・トークンの発行・失効の API は TS 版のまま (C++ 版は後の段)。拠点への配信 (outbox)・設定の配布・調査・発言の中継は Nexus 側の役割なので入れない。台帳は TS 版と同じくプロセスのメモリに置き、5 秒ごとに期限切れを見回る。`/v1/federation/tasks` は人の認証 (P5) が入るまで loopback の接続元だけ受け、それ以外は 403。同じ拠点を TS 版の口と取り合わないよう、入れ替えまでは別のポート・別の拠点で試す。
21. P4c の Gen5 の実装のジョブ: TS 版は Cc が実装のセッションを起こしていた (implement-job.ts)。C++ 版は Cc から LLM を起動しないので、実装のジョブは依頼文をタスク台帳に積み (`gen5/implement_job`、口は `gen5/task_port` の `TaskDistributor`、台帳へのつなぎは `federation/ledger_distributor`)、ランナーの結果を 1 分ごとに見に行く。積んだら `cc:gen5-implement-started` (ステップ 7 のシグナル、TS と同じキー)、済めば `cc:gen5-implement-finished`、精査で止まれば `cc:gen5-implement-refused`、作業の失敗と 24 時間配られないときは `cc:gen5-implement-failed` を積む (finished は C++ 版で足した種類で、シグナルではない)。台帳はメモリなので、Cc が再起動して答えが無いときは積み直す (作業ブランチは元の記録から決まるので同じ名前、記録は別のキー)。依頼は社内 (internal)・未信頼でない印で出す (契約は配り先で決まる。決定 24)。依頼文は TS 版の手順のうち「Revisor へは Cc の手順で出す」を外し、作業ブランチへのコミットと要約だけを頼む。ランナーから Revisor へローカル PR を出す道はまだ無い (Nexus 側と合わせて決める)。連合の口 (`CONCORDIA_FEDERATION_LISTEN=1`) と送り手 (`CONCORDIA_GEN5_PROJECTS`) の両方があるときだけ動く。提案 (Calliope の skills の構造化した出力が要る)・採用 (Actio の API への書き込み)・再試遊 (argv の起動) は、ランナーの今の作業の形 (claude -p と要約) に乗らないので手を付けず pending のまま残す。
22. P5a の入口: TS 版 `src/web-sso/` を `web_sso/` に移した (判定・文言・status・Cookie の形は同じ。公開側は Cernere の project WS で verify / login し、届かなければ 503 で断ってローカル判定へ戻さない)。Cernere の WS は Beast の WebSocket で 1 本持ち、project token は期限の 60 秒前まで使い回す。公開側の要求は Cernere を待つので I/O の糸から外して作業の列で答える。見る人は要求ごとに決める (`http/access`): 公開ホストで通った人は Cernere の利用者 ID と管理者 (通るのは owner / admin だけ)、公開側でない要求は誰でもない人で、管理トークン (`CONCORDIA_ADMIN_TOKEN`、ヘッダー `x-concordia-admin-token`、TS 版と同じ定数時間の比較で、取り出したら env から消す) が一致したときだけ管理者。ローカルの要求は今の境界のまま通すが、owner 付きの要件は管理トークン無しには見せない (同じ機械の AI セッションも loopback の口を叩けるため。TS 版の管理の口が管理トークンを求めるのと同じ考え)。`/v1/federation/tasks` は管理者か、公開側でない loopback の内側だけ。cloudflared は同じ機械から来るので、公開ホストを設定していなくてもトンネル由来のヘッダー (cf-ray など) が付いた要求は公開側として扱い、loopback 限りの口を開けない。
23. P5b の名簿: TS 版 `src/staff/` と `src/db/staff-repo.ts`・`src/api/staff.ts` を `staff/` と `http/staff_routes` に移した。表 `staff_members` は TS 版と同じ形で、同じ DB のファイルを別の接続で使う (無ければ作り、列が足りなければ起動しない)。役職の列の想定外の値は staff に丸め、platform が discord / slack 以外の行は名簿に出さない。本社から配られた役職は `schema_meta` から読み、表が無ければ配られていない扱い。操作の表 (spawn・end-session なども含む 9 つ) は C++ 版の Cc では使わない操作も含めて TS 版と同じにしておく (Web UI の権限表がこの凡例を描くのと、Discord / Slack を P6 でつなぐときに同じ判定を使うため)。持ち主の判定 (`CONCORDIA_OWNER_*`・`CONCORDIA_TRUSTED_INPUT_*`) は純関数と env の読み取りまでで、起動時には読まない (使うのは P6 の Discord / Slack の入口。今読むと「誰も spawn できない」の警告だけが出て紛らわしい)。`/v1/staff` の更新は TS 版の adminActorGuard と同じく、入口 (公開側なら Cernere SSO) を通った後で管理トークンだけを見る (公開側でも通った人がトークンを持っていれば更新できる)。読み取りは TS 版どおり誰でも。名簿の変更の通知 (`staff.access_changed`) は呼び出し口だけを置き、受け手は P6。
24. 配るタスクの契約 (2026-12-14 利用者の決定「個人契約にする」、本部レビュー §8.4): 契約は配り先のランナーの種類で決める (`federation::contract_for`)。個人のランナー (各機械の Nexus) へは持ち主の個人契約 (`subscription`、CLI のログインのサブスク)、管制が専用と登録した組織のランナー (Nexus とは別の、組織の Cc の機械で動く仕組み) へは組織キー (`org-key`)。ランナーが claim でその契約を申告していなければ配らず、待ちの理由は `contract`。貸出 (task-assign) の `contract` にもこの値を書く。フレームで受ける契約は `org-key` と `subscription` の 2 つで、申告は最大 2 つ。名前は Nexus の `contract_name` と同じ `subscription`。今の Nexus #2 のランナーは `org-key` だけを申告し、`org-key` 以外の貸出を断る作りなので、Nexus 側で個人契約の仕事を受けるようにするまで Nexus には配られない (Nexus #1 / #2 には手を入れない。Nexus 側の作業として残す)。未信頼の入力は今までどおり組織の専用ランナーにだけ渡すので、他人の依頼が個人契約で動くことはない。
25. P4d の拠点の登録簿の口: TS 版 `src/api/federation.ts` のうち、一覧 (`GET /v1/federation`)・登録とトークンの発行 (`POST /v1/federation/sites`)・失効 (`POST /v1/federation/sites/:id/revoke`) だけを `http/federation_routes` に移した (応答の形・409 / 404 の本文・入力の検査の文言は TS 版と同じ。zod 3 に同じ入力を通して一致を確かめた)。一覧は `/v1/federation/tasks` と同じく管理者か公開側でない loopback だけ。登録と失効は拠点を台帳につなぐ鍵を配る操作なので、TS 版 (loopback を信じる) より絞り、`/v1/staff` の更新と同じく管理トークンが一致したときだけ受ける。失効すると、つながっている拠点を `revoked` で切る。一覧の `pending_events` (拠点への配信の未送の数) は outbox が Nexus 側の役割なので出さない。担当 guild・Villa PC との対応・担当プロジェクト (`/spawn` の振り分け)・設定の再配布・調査 (inquiries)・拠点ロール (`/site`) は Nexus 側の役割、口の設定 (`/listener`) は C++ 版では env だけなので、どれも置かずに理由付きの 404 を返す。担当 guild と Villa PC の列は表にあれば一覧に出す (書かない)。zod の検査の写しは `/v1/staff` と共有の `http/zod_check` に移した。
26. Nexus の観測とカードの受け口: nexus-split §6 の「Nexus → Cc は観測とカードだけ」を Cc 側で受ける形を `spec/feature/nexus-cc-intake.md` に決めて `/v1/nexus` を置いた。Nexus #1/#2 には送り手がまだ無いので、取り決めは Cc 側から先に出し、Nexus 側はこの形で送る。名乗りは連合の拠点のトークン (拠点 ID のヘッダーと Bearer) で、Nexus 専用の鍵 (R6)。管理トークンや内部トークンは使わない。接続元は loopback か tailnet だけで、公開側 (トンネル由来) は断る。観測は DUET.md の形 (source は nexus) をメモリに写すだけで DB には残さない (15 分で古い印、24 時間で忘れる、拠点を失効すると消す)。カードは管制カードへ `nexus-judgment:<拠点 ID>` の出所で写し、出所が正本 (complete の報告に無いカードは resolved_at_source で閉じる。Cc の人が捨てたカードは開け直さない)。持ち主は env `CONCORDIA_NEXUS_OWNERS` (拠点 ID=Cernere の利用者 ID) で決め、対応が無ければ管理者だけが見える (M7)。カードの答えを Nexus が取りに来る口と、管理者だけの使用量の表示は続き。
27. カードへの持ち主の回答: nexus-split §6 の Cc → Nexus を `POST /v1/control/cards/:id/answer` (持ち主が置く) と `GET /v1/nexus/answers`・`POST /v1/nexus/answers/ack` (Nexus が拠点のトークンで取りに来て受け取った印を付ける) にした (`spec/feature/nexus-cc-intake.md` 第 4 章)。答えられるのは Cernere の SSO で名乗った持ち主本人だけで、管理者でも持ち主でなければ断る (T4、Cc が乗っ取られても持ち主の判断を作れないようにする)。対応の無い拠点のカードには誰も答えられない。今の入口では SSO の名乗りは公開側だけで付くので、手元 (loopback) からは答えられない。書き込みは `application/json` だけ受ける (SameSite=Lax の Cookie に重ねてフォームからの書き込みを断つ)。まだ渡していない回答はカード 1 枚に 1 件で、答え直すと上書き。回答は新しい表 `nexus_card_answers` に残す (TS 版には無い表で、足すだけ)。カードは Cc から閉じず、Nexus の次の報告で閉じる。
28. P6 の範囲と順番: TS 版の通知・人の入口 (`src/discord`・`src/slack`・`src/line-webhook`・`src/push`・`src/discord-chat-relay`・`src/messages`) を読み、残す機能に使うもの (A)・セッションの起動や生きた Claude のセッションのためだけのもの (B)・判断が要るもの (C) に分けた。Discord 直下はおよそ A 8,300 行・B 11,200 行・C 9,700 行、Slack は A 250 行・B 1,700 行・C 2,000 行、LINE の中継とチャットの中継は全部 A、`src/messages` は全部 B。B は C++ に移さない (セッションの受け口・転記・注入・質問と許可・forum-spawn・auto-loop・relay-health・セッションの slash コマンドなど)。TS 版には共通の送り手が無く、各機能が直に送っているので、C++ 版では送り手 (`notify/`) を先に置き、機能はそれを使う。順番は次のとおり。
    - P6a (済、12-14): 管制カードの催促。TS 版 reminder-policy / reminder-runner を `control_cards/reminder` に写し (30 分あける・深夜帯は出さない・本文のメンションを無効にする・送れたときだけ記録)、1 分ごとに回す。届け先は Discord の管制チャンネルへ REST (`notify/discord_rest`、allowed_mentions は空、429 は短ければ 1 回だけ送り直す)。設定は env だけ (`CONCORDIA_DISCORD_ENABLED`・`CONCORDIA_DISCORD_TOKEN`・`CONCORDIA_DISCORD_CONTROL_CHANNEL_ID`)。TS 版の `discord_config` の値 (暗号化) は設定画面 (P8) と一緒に読む。TS 版では管制チャンネルへの予備の届け先が LLM の管制セッションが有効なときだけ使えたが、C++ 版は Cc が LLM を起動しないので、管制チャンネルへ直に出す。持ち主の付いたカード (Nexus のカードなど個人のもの) は共有の管制チャンネルに出さない (M7。見る口は持ち主と管理者だけ)。依頼窓口のスレッドへの催促 (担当者をメンション) は依頼窓口を移す P7 で足す。
    - P6b: Discord の Gateway (Beast の WebSocket) と、残す slash コマンド (`/bug`・`/budget`・`/confirm`・`/project`・`/projects`・`/prs`・`/rv-prs`・`/stat`・`/team-goal`・`/team-role` など)、Hub の状態メッセージ、指令ブリッジのチャンネル、社員名簿の変更の知らせ。
    - P6c: LINE の中継 (`/hooks/line/...`) と Discord のチャットの中継 (登録したサービスへ回して返事を戻す)。
    - P6d: Web Push。TS 版の知らせのきっかけはすべてセッションのイベントで消えるので、カードが開いたときと催促のときに変える。購読は利用者に結び付いていないので、持ち主の付いたカードは購読を利用者に結び付けるまで送らない (推奨)。
    - P6e: Slack の Socket Mode と `/concordia` の stat / prs / help、催促の写し。
    - C の推奨 (あなたの指示で変える): 拠点のセッションの発言・質問を本社の Discord へ出す部分 (`federation-egress`・`federation-question`) は Nexus / 拠点が自分で出すことにし、Cc には移さない。LLM で動く組織の機能 (チームの議論・日々の目標・knowledge-flow) は、Cc 自身の推論 (組織名義の API キー) として P9 で移すかを決める。相談 (`consult`・`hideout`) はチャンネルの作成と閲覧者の管理だけ残し、相談セッションを結ぶ部分は消す。雑務 (`chores`) と巡回 (`patrol`)・`powershell` はセッションを起動するので移さない。`actio-triage` と `domain-review` は P7 で中身を見て決める。
