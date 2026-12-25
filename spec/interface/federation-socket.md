---
type: interface
title: "連合の WebSocket"
service: concordia
domain: federation
status: implemented
related:
  - ./README.md
  - ./nexus.md
  - ../feature/nexus-cc-intake.md
  - ../feature/federation-link.md
updated: 2026-12-25
---

# 連合の WebSocket

各自の Nexus と組織の専用ランナー (以下「拠点」) が Cc につなぐ、1 本の WebSocket `/federation/ws`。仕事の貸し出し (`task-*`) と、
動いているセッションとの会話 (`chat-*`) が流れる。API の全体は [README.md](README.md)、同じ拠点が使う HTTP は [nexus.md](nexus.md)。

- C++ 版の口だけを書く。TS 版の口 ([連合リンク基盤](../feature/federation-link.md)) は同じ道と握手を使うが、`task-*` と `chat-*` を持たず、
  C++ 版は TS 版の `event`・`ack`・`config-*`・`ingress`・`egress`・`inquiry`・`mirror`・`activity-report` を持たない。
- 会話の文の形は [受け口 第 9 章](../feature/nexus-cc-intake.md#9-セッションの会話-連合リンクの-chat--フレーム)が正本で、ここには写さない。

## 待ち受け

| 項目 | 値 |
|---|---|
| 立てる条件 | `CONCORDIA_FEDERATION_LISTEN=1`、組織モード、`CONCORDIA_DB_PATH`、復号の鍵 (`CONCORDIA_SECRET_KEY` か、作業フォルダの `concordia.secret.key`)。どれかが足りなければ起動しない |
| ポート | `CONCORDIA_FEDERATION_LISTEN_PORT` (1〜65535)。必須で、既定は無い。`/v1` の HTTP とは別 |
| アドレス | `CONCORDIA_FEDERATION_LISTEN_HOST`。既定は `127.0.0.1`。名前なら、引いた結果の 1 つめだけで待つ |
| 接続元 | loopback と tailnet (`100.64.0.0/10`、`fd7a:115c:a1e0::/48`) の IP だけ。`CONCORDIA_FEDERATION_ALLOW_ANY_REMOTE=1` で外せる (TLS を終える前段が別の機械にあるときだけ) |
| 暗号 | 口は平文の `ws://`。経路の暗号は tailnet か、前段の `wss://` に任せる |
| 道 | `/federation/ws` だけ。ほかの道と、WebSocket でない要求は 404 `{"error":"federation endpoint is WebSocket only"}` |
| 切り替えの要求 | 10 秒以内。ヘッダー 8 KiB、本文 1 KiB |

## 接続の決まり

### 握手と認証

1. WebSocket につながったら、拠点は 10 秒以内に、最初のフレームとして [`link.hello`](#linkhello) を送る。
2. Cc は、拠点 ID とトークンを登録簿と比べる。未登録・失効・不一致は、どれも同じ断り方をする。
3. 通れば [`link.welcome`](#linkwelcome) を返す。同じ拠点の前の接続は `replaced` で閉じる。拠点ごとに、生きている接続は 1 本。
4. 仕事を受ける拠点は、`welcome` の後に [`task.claim`](#taskclaim) を送る。前の接続の申告は引き継がないものとして、つながるたびに送る。

認証の後も、`task-*` と `chat-*` は、フレームごとに拠点が失効していないかを確かめる。失効していれば読まずに捨てる。

| 上限 | 値 | 超えたとき |
|---|---|---|
| `hello` 待ちの接続 | 全体 64、接続元ごとに 4 | 1013 `try again later` |
| 認証の失敗 | 接続元ごとに、60 秒で 5 回 (トークン違い、`hello` でない・読めない・大きすぎる最初のフレーム。時間切れは数えない) | 窓が過ぎるまで、つないだ直後に 1008 `rate limited`。正しい `hello` が 1 度通れば、数は消える |

### フレーム

- 1 フレームが 1 つの JSON (UTF-8、文字のフレーム)。`{"v":1,"type":"…", …}`。
- 版は `v`。1 以外は断る。`chat-*` だけは `v` が無くてもよい。項目の追加は互換、意味の変更と削除は互換でない。
- 知らない項目は無視する。ただし `capabilities` と `usage` の中の知らない項目は、フレームごと断る。
- `hello` と `task-*` の任意の項目は、無いときに `null` を入れず省く (`null` はフレームごと断る)。`chat-*` は `null` を「無い」と読む。
- 文字数は UTF-16 の単位で数える。時刻は epoch ms の整数。

| 向き | 大きさの上限 | 超えたとき |
|---|---|---|
| 拠点 → Cc、認証の前 | 8 KiB | `error` `invalid_frame` と 1008 (64 KiB も超えたら 1009 だけ) |
| 拠点 → Cc、認証の後 | 64 KiB | 1009 で切れる。`error` は送らない |
| Cc → 拠点 | `task-assign` は 32 件までを 1 フレームにまとめるので、日本語で約 1 MB になりうる。ほかは 64 KiB に収まる | 拠点の側で決まる |

認証の後に、読めないフレーム・知らない種別・Cc が受けない向きのフレームが届いたら、**記録に残して捨て、何も返さない。接続は続く。**
返事の要る物に返事が無ければ、拠点は [状態の表](#貸し出しの状態)に従って送り直す。

### 生存確認

| 見る側 | 決まり |
|---|---|
| Cc | 25 秒何も届かなければ ping を送り、50 秒何も届かなければ (pong も含む)、閉じる挨拶をせずに切る |
| 拠点 | 70 秒 (ping も含めて) 何も届かなければ、切ってつなぎ直す |

生存確認は接続のためで、貸し出しの期限は延びない。延ばすのは [`task.heartbeat`](#taskheartbeat) だけ。

### 閉じる番号

| 番号 | 理由の文 | 直前の `error` | 条件 | 拠点がすること |
|---|---|---|---|---|
| 1000 | `replaced` | `replaced` | 同じ拠点の新しい接続が通った | つなぎ直さない |
| 1000 | `revoked` | `revoked` | 拠点を失効させた | 止めて、持ち主に見せる |
| 1001 | `hq shutting down` | なし | Cc が止まる | 間を空けてつなぎ直す |
| 1008 | `remote not allowed` | なし | 許していない接続元 | 止めて、持ち主に見せる |
| 1008 | `rate limited` | なし | 認証の失敗が続いた | 60 秒より長く待つ |
| 1008 | `hello timeout` | `auth_failed` | 10 秒、`hello` が無い | つなぎ直す |
| 1008 | `hello required` | `auth_failed` | 最初のフレームが `hello` でない | 作りを直す |
| 1008 | `auth failed` | `auth_failed` | 拠点 ID かトークンが通らない | 止めて、持ち主に見せる |
| 1008 | `unsupported_version` | `unsupported_version` | 最初のフレームの版が違う | 更新を待つ |
| 1008 | `invalid_frame`・`unknown_type`・`frame too large` | `invalid_frame` | 最初のフレームが読めない | 作りを直す |
| 1009 | (層が決める) | なし | 認証の後に 64 KiB を超えた | 分けて送る |
| 1013 | `try again later` | なし | `hello` 待ちが多い | 間を空けてつなぎ直す |

生存確認で切れたときと、相手が落ちたときは、番号が無い (1006 と見える)。

切断の後に残る物:

| 物 | 切れた後 |
|---|---|
| 貸し出し | 期限まで残る。つなぎ直して `task.heartbeat` か結果を送れば続けられる |
| 申告 (能力と空き) | 新しい仕事を配らない。つなぎ直した後の `task.claim` で戻る |
| 出し終えていない Cc のフレーム | 捨てる。送り直さない |
| 会話 | 見ている人がいれば、つなぎ直した後に Cc が `chat-watch` を送り直す |
| Cc の再起動 | 台帳・貸し出し・会話が全部消える。前の `assignment_id` への `task.heartbeat` には null、結果には `unknown-assignment` が返る |

## 補足

`←` は拠点 → Cc、`→` は Cc → 拠点。使う相手は、`link` と `task` が各自の Nexus と専用ランナー、`chat` が各自の Nexus。

## link.hello

拠点が名乗る。接続の最初のフレームで、認証の前に受けるのはこれだけ。副作用: 登録簿の、最後につながった時刻・版・種類を書き換える。

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `site_id` | 文字列 | 必須 | 英小文字・数字・`-`、2〜64 文字、先頭は英数字 |
| `token` | 文字列 | 必須 | 1〜512 文字。登録したときに 1 度だけ渡された値 |
| `site_version` | 文字列 | 任意 | 100 文字まで |
| `platform` | 文字列 | 任意 | `win32` / `darwin` だけ。**ほかの値を入れると接続ごと断るので、その機種では省く** |

| 入力・状況 | 期待結果 |
|---|---|
| 正しい名乗り | `welcome`。テスト済み: `federation_listener_test.cpp` |
| 違うトークン、`hello` でない、壊れた JSON、9000 バイト | `error` と 1008。テスト済み: `federation_listener_test.cpp` |
| 2 本めの接続 | 1 本めが `replaced`。テスト済み: `federation_listener_test.cpp` |

認証の後にもう一度送った `hello` は、記録に残して捨てる。

## link.welcome

認証が通った印。項目は `hq_version` (Cc の版の文字列) と `pending_events` (C++ 版では常に 0)。これより前に、Cc がほかのフレームを送ることは無い。

## link.error

閉じる前の知らせ。項目は `code` と `message` (人が読む文。500 文字まで)。

| `code` | 条件 |
|---|---|
| `auth_failed` | トークンが通らない、`hello` でない、時間切れ |
| `unsupported_version` | 最初のフレームの `v` が 1 でない |
| `invalid_frame` | 最初のフレームが読めない・大きすぎる・知らない種別 |
| `replaced` / `revoked` | 新しい接続に替わった / 失効した |

`error` の後は必ず閉じる。認証の後の、形の違うフレームには使わない ([フレーム](#フレーム))。

---

## 仕事の貸し出し

Cc は AI を動かさず、台帳 (Cc のメモリ) の仕事を拠点へ貸し出す。1 つの仕事に、有効な貸し出しは 1 つだけ。

## task.claim

| 項目 | 内容 |
|---|---|
| 目的 | 拠点が、受けられる仕事の種類と **いま空いている数** を申告し、仕事を求める |
| 副作用 | その拠点の前の申告を全部置き換え、配れる仕事をすぐに貸し出す |
| 答え | 必ず `task-assign`。配る物が無ければ `assignments:[]` |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `request_id` | 文字列 | 必須 | 1〜100 文字。次に送り直すまで、Cc が後から配る `task-assign` にも同じ値が入る |
| `capacity` | 整数 | 必須 | 0〜32。**全部の枠でなく、いま新しく受けられる数**。受けたくない間は 0 |
| `capabilities.runner_kind` | 文字列 | 必須 | `personal` / `org-dedicated`。後者は、Cc が `CONCORDIA_FEDERATION_DEDICATED_RUNNERS` に登録した拠点だけで認め、ほかは `personal` と読み替える |
| `capabilities.providers` | 文字列の配列 | 必須 | 0〜20 件、1 つ 1〜100 文字 |
| `capabilities.projects` | 文字列の配列 | 必須 | 0〜200 件、1 つ 1〜100 文字 |
| `capabilities.contracts` | 文字列の配列 | 必須 | 0〜2 件。`subscription` / `org-key` |
| `capabilities.data_class_max` | 文字列 | 必須 | `public` < `internal` < `confidential` < `customer-data` < `personal-data` |

空きの数え方: Cc は `capacity` を受けたまま覚え、貸し出すたびに 1 減らす。結果や精査の答えを受けても増やさない。だから **拠点は、枠が空くたびに `task-claim` を送る**。
`task-claim` と `task-assign` が行き違うことがある。Cc は、配ってから 10 秒たたず、まだ一度も延ばされていない貸し出しを、届いた `capacity` から引く。引き過ぎは次の `task-claim` で直る。

配る決まり:

- 古い仕事から順に見て、次の条件が全部合う拠点のうち、貸し出し中が少ない所、同じなら拠点 ID の小さい所へ渡す。
- 合わないときの理由は、見る順に `disconnected`、`full`、`contract`、`provider`、`project`、`data-class`、`untrusted-needs-dedicated`、`approval-required`。
- 契約は拠点の種類で決まる。`personal` には `subscription`、`org-dedicated` には `org-key`。外の人の文が混ざる仕事は `org-dedicated` だけ。`personal-data` の仕事は、`approval` が無ければ `personal` へ渡さない。
- 1 度断った拠点には、同じ仕事を二度と渡さない (Cc の再起動まで)。理由は `declined`。

| 入力・状況 | 期待結果 |
|---|---|
| 配る物が無い | `assignments:[]`。テスト済み: `federation_ledger_test.cpp` |
| 条件の合わない仕事 | 配らず、上の順の最初の理由。テスト済み: `federation_policy_test.cpp` |
| 申告の後に載った仕事 | 申告を待たずに配る。テスト済み: `federation_ledger_test.cpp` |

## task.assign

| 項目 | 内容 |
|---|---|
| 目的 | Cc が拠点へ仕事を貸し出す。`task-claim` の答えとしても、後から仕事が載ったときにも届く |
| 副作用 | 台帳の仕事を貸し出し中にし、配った回数を 1 増やす |
| 答え | このフレームへの受領は無い。拠点は [`task.heartbeat`](#taskheartbeat) で持っていることを示し、[`task.verdict`](#taskverdict) か [`task.result`](#taskresult) で終える |
| `timeoutMs` | 604800000 (7 日)。根拠は[委託のチェーン](requests.md#委託のチェーン)。今は全体の期限が無い。貸し出しは 5 分で切れるが、延ばせる回数にも受け手を待つ時間にも上限が無い |
| `retainMs` / `durable` / `cancel` | Cc が動いている間 / `false` / `none` (拠点へ止めるよう頼む口は無い。`task-lease` の null だけが止める合図) |
| 同時に進める数 | 拠点ごとに、申告した空きまで |

| 項目 | 型 | 値域と意味 |
|---|---|---|
| `request_id` | 文字列 | 最後の `task-claim` の値 |
| `assignments[]` | 配列 | 0〜32 件 |
| `.assignment_id` | 文字列 | この貸し出しの ID。渡し直すたびに変わる。この後のフレームはこれを使う |
| `.task_id` | 文字列 | 台帳の仕事の ID。渡し直しても変わらない |
| `.lease_expires_at` | 整数 | 貸し出しの期限。貸し出してから 5 分 |
| `.contract` | 文字列 | `subscription` / `org-key`。この契約で動かす |
| `.stage` | 文字列 | `review` (始めてよいかの精査) / `work` (作業) |
| `.project`・`.provider` | 文字列 | 申告にある値 |
| `.data_class` | 文字列 | 申告の上限まで。`personal` の拠点に届く `personal-data` には、必ず `approval` が付く |
| `.untrusted_input` | 真偽 | 外の人の文が混ざるか |
| `.brief` | 文字列 | 依頼の本文。1〜8000 文字 |
| `.approval` | オブジェクト | 任意。人が承認した印。形は [受け口 第 10 章](../feature/nexus-cc-intake.md#10-承認された作業の印-task-assign-の-approval)。精査の段・作業の段・渡し直しの全部に同じ物が付く |

### チェーンの形

```text
task                       台帳の仕事 1 件
├─ review                  精査。貸し出しごとに 1 つ (上限 3、前の貸し出しが終わってから次)
└─ work    after review    作業。貸し出しごとに 1 つ (上限 3、同上)
```

初めから作業の段で載せた仕事には `review` が無い。

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `review`。`key` は `assignment_id` | - | 必須 | `verdict:文字列, reason:文字列` | `declined` (ほかの拠点で再試行可。効果なし)、`lease-expired` (再試行可。始まっていたかは不明)、`needs-human`・`rejected` (再試行不可) | `nexus` か専用ランナー (LLM) | 計っていない。貸し出し 1 回は 5 分で、延ばせる |
| `work`。`key` は `assignment_id` | `review` | 必須 | `outcome:文字列, summary:文字列, resultUrl:文字列, usage` | `declined`・`lease-expired` (同上。ただし枝や PR などの効果が残りうる)、`failed` (再試行不可。効果は不明) | 同上 | 同上 |

- 深さは 2、単位の数は最大 7 (根 1、精査 3、作業 3)。拠点の中の段は数えていない。載せるときは `unitLimit` で渡す。
- 並列の兄弟は無い。3 回とも断られるか期限が切れたら、根は `failed`。
- 精査の答えが `already-done` なら、`work` は作らずに根を成功にする。
- 途中の結果 (精査の理由) は、台帳を読む口で見せるだけで、次の仕事の根拠にしない。
- 今は途中の状態を push しない。台帳を読む側が `/v1/federation/tasks` を読み直す。

### 貸し出しの状態

業務の状態は、チェーンの単位の状態とは別の語である。

| 今の状態 | 起きたこと | 次 |
|---|---|---|
| `queued` | 条件の合う拠点がある | `leased`。配った回数を 1 増やし、期限は 5 分後 |
| `queued` | `task-assign` を渡せなかった (つながっていない) | すぐ `queued` に戻る。回数は増えたままで、3 回めなら `failed` |
| `queued` | 1 度も貸し出していないか、断られて戻った仕事を、載せた側 (オートループ) が取り下げる | 台帳から消える |
| `leased` | 期限の前の `task-heartbeat` | `leased`。期限は、受けた時刻の 5 分後 |
| `leased` | 期限切れ (5 秒ごとに見る) | `queued`。3 回めなら `failed` |
| `leased` | `verdict` `proceed` | `queued` で `work` の段になり、回数は 0 に戻る。空きがあれば、続けて貸し出す |
| `leased` | `verdict` `already-done` / `needs-human` / `reject` | `done` / `needs-human` / `rejected` |
| `leased` | `result` `done` / `failed` | `done` / `failed` |
| `leased` | `result` `declined` | `queued`。3 回めなら `failed`。その拠点には二度と渡さない |
| `done`・`failed`・`needs-human`・`rejected` | - | 終わり。変わらない |

`verdict` と `result` は、段に関わらず受ける。精査の段に `result` の `done` を返すと、作業をせずに `done` になる。作業の段に `proceed` を返すと、もう一度作業として配り直す。拠点は、精査には `verdict` (断るときと失敗だけ `result`)、作業には `result` を使う。

拠点が送り直してよいか:

| 結果が分からない物 | 送り直し |
|---|---|
| `task-claim` の答えが無い | 送り直してよい。最後の申告だけが効く |
| `task-heartbeat` の答えが無い | 送り直してよい。期限までに延びなければ、作業を止める |
| `task-verdict`・`task-result` の答えが無い | 同じ物を送り直す。受け取り済みなら `accepted:true`、`reason:"duplicate"` |

### 受け入れケース

| 入力・状況 | 期待結果 |
|---|---|
| 精査 `proceed`、続いて作業 `done` | `done`。テスト済み: `federation_ledger_test.cpp` |
| 1 秒で終わらない作業 (チェーンに載せた後) | 1 秒で `pending`。終わったら push。今は `task-assign` の後に、時間を置いて結果が届く |
| 断られる | 別の拠点へ。同じ拠点には渡さない。テスト済み: `federation_ledger_test.cpp` |
| 期限切れが 3 回 | `failed`。テスト済み: `federation_ledger_test.cpp` |
| 承認の印の付いた仕事 | 両方の段と渡し直しに付く。テスト済み: `federation_ledger_test.cpp` |

## task.heartbeat

拠点が、持っている貸し出しの期限を延ばす。答えは `task-lease`。

要求は `assignment_ids` だけ (必須、1〜32 件、1 つ 1〜100 文字)。持っている物が無ければ送らない。

`task-lease` の `leases[]` は、送った順に、`assignment_id` と `lease_expires_at` (整数か null)。

| `lease_expires_at` | 意味 | 拠点がすること |
|---|---|---|
| 整数 | 受けた時刻の 5 分後まで延びた | 続ける |
| null | 期限切れ、ほかの拠点の物、終わった物、知らない ID (Cc の再起動の後も) | その作業を止め、枠が空いたら `task-claim` を送る |

送る間隔は拠点が決める。1 度の抜けで切れないよう、2 分より短くする。

| 入力・状況 | 期待結果 |
|---|---|
| 持ち主・期限の前 | 延びる。テスト済み: `federation_ledger_test.cpp` |
| 期限切れ、渡し直した後の古い ID | null。テスト済み: `federation_ledger_test.cpp` |

## task.verdict

精査の答え。答えは [`task.result-ack`](#taskresult-ack)。副作用は [貸し出しの状態](#貸し出しの状態)。

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `assignment_id` | 文字列 | 必須 | 1〜100 文字 |
| `verdict` | 文字列 | 必須 | `proceed` (始めてよい) / `already-done` (もう済んでいる) / `needs-human` (人が決める) / `reject` (やらない) |
| `reason` | 文字列 | 必須 | 0〜2000 文字 |

`proceed` を受けると、Cc は、空きが残っている拠点へ作業の段をすぐに配る。同じ拠点に、`task-result-ack` に続けて `task-assign` が届くことがある。この後に送る `task-claim` の `capacity` は、その分を引いた数にする。10 秒以内の行き違いは Cc の側でも引く。

| 入力・状況 | 期待結果 |
|---|---|
| 4 つの答え | それぞれの状態になる。テスト済み: `federation_policy_test.cpp` |

## task.result

作業の結果か、断り。答えは [`task.result-ack`](#taskresult-ack)。副作用は [貸し出しの状態](#貸し出しの状態)と、使用量の行 (`CONCORDIA_NEXUS_USAGE=1` のとき、受け付けた 1 度だけ)。

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `assignment_id` | 文字列 | 必須 | 1〜100 文字 |
| `outcome` | 文字列 | 必須 | `done` / `failed` / `declined` (始めずに断った) |
| `summary` | 文字列 | 必須 | 0〜4000 文字 |
| `result_url` | 文字列 | 任意 | 2000 文字まで。読める URL |
| `usage` | オブジェクト | 任意 | `input_tokens`・`output_tokens` (0 以上の整数、どちらも必須)。無ければ「使用量の分からない仕事」と数える |

`declined` には、断った理由の種類を書く欄が無い。枠がいっぱいで一時的に断った物も、その拠点には二度と渡さない。

| 入力・状況 | 期待結果 |
|---|---|
| 同じ結果の再送 | `duplicate`。台帳も使用量も増えない。テスト済み: `federation_ledger_test.cpp`、`nexus_usage_test.cpp` |
| 持ち主でない拠点、期限の後 | 受け付けない。テスト済み: `federation_policy_test.cpp` |

## task.result-ack

`task-verdict` と `task-result` への答え。項目は `assignment_id`、`accepted` (真偽)、`reason` (無いことがある)。

| `accepted` | `reason` | 意味 | 拠点がすること |
|---|---|---|---|
| `true` | 無し | 受け付けた | 控えを消す |
| `true` | `duplicate` | 前に受け付けた物と同じ貸し出し | 控えを消す |
| `false` | `expired` | 期限が切れ、まだ誰にも渡し直していない | 控えを消す。結果は台帳に残らない |
| `false` | `unknown-assignment` | 知らない ID。渡し直した後か、Cc の再起動の後 | 控えを消し、持ち主に見せる |
| `false` | `not-holder` | ほかの拠点の貸し出し | 控えを消す |

`false` は、送り直しても変わらない。

---

## 会話

`chat-*` は、`CONCORDIA_SESSION_CHAT=1` のときだけ使う。切のときは、届いた `chat-*` を記録もせずに捨て、Cc からも出さない。
項目と値域は [受け口 9.2・9.3](../feature/nexus-cc-intake.md#92-cc--nexus)、上限と細かい扱いは [受け口 9.7](../feature/nexus-cc-intake.md#97-cc-の実装で決めた数と形)、
画面の側の口は [nexus.md](nexus.md#動いているセッションとの会話)。ここには、流れと、そこに無い事だけを書く。

## chat.watch / chat.unwatch

`chat-watch` は、画面が読み始めたときに 1 度と、拠点がつなぎ直したときに送る。Cc が送る `limit` は常に 100、`request_id` は `cw-` で始まる。
答えは `chat-snapshot` か `chat-closed`。10 秒何も届かなければ、画面には「対応していない」と見せるが、見るのはやめない。遅れて届けば流れ始める。

`chat-unwatch` は、30 秒読まれなくなったときに送る。閉じた走行と、切れている拠点には送らない。行き違いで後から届いた文は、読まずに捨てる。

見始め・送り直し・時間切れは、テスト済み: `session_chat_test.cpp`。

## chat.send / chat.reply / chat.control

画面の要求 1 つにつき、フレームを 1 度だけ送る。チェーンの形・期限・失敗の扱いは、[画面の口の節](nexus.md#chat-sessionssend--chat-sessionsreply--chat-sessionscontrol)の `delivery` にあたる。
`request_id` は画面が付けた値 (英数字と `._:-`、100 文字まで) で、`sent_at` は Cc が受けた時刻。Cc は、切れても時間が切れても、自分からは送り直さない。

## chat.snapshot / chat.messages / chat.closed

| 種別 | Cc の扱い |
|---|---|
| `chat-snapshot` | 1 つめで「流れている」と見せる。`more` と `request_id` は使わない |
| `chat-messages` | 1 フレーム 200 件まで受ける (約束は 50 件)。超えるとフレームごと捨てる |
| `chat-closed` | 見るのを終える。`reason` が英小文字と `_` の 40 文字まででなければ `unknown` |

見ていない走行の文は捨てる。形の違う文は 1 件だけ除き、残りを受ける。同じ `id` は `rev` の大きい物だけが残る。`chat-*` では、登録簿の「最後に見えた時刻」を進めない。
テスト済み: `federation_protocol_test.cpp`、`session_chat_test.cpp`。

## chat.ack

`chat-send`・`chat-reply`・`chat-control` への答え。`request_id` (1〜100 文字)、`result` (`accepted` / `rejected` / `unknown`)、`reason` (任意)。
`result` がほかの語なら、フレームごと捨てる。`accepted` と `rejected` は 1 度決まったら変わらず、`unknown` と待ちだけが、届いた答えで決まる。30 秒待って無ければ、画面には `unknown` と見せる。

## link.usage-report

廃止。古い拠点が送ってきても、本文を読まず、接続ごとに 1 度だけ「更新が要る」と記録して捨てる。答えは無い。使用量は [`nexus.usage-report`](nexus.md#nexususage-report) で送る。
