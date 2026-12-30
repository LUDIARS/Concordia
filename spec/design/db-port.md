# 非同期の DB の口 (Postgres 移行の C-1)

Concordia の DB を SQLite (better-sqlite3、同期) から Postgres へ移すための、最初の段 (段階 A「非同期の口」)。
呼ぶ側を `await` する 1 つの口越しに DB へ触る形へ直し、中身はまだ SQLite のまま動かす。
後で Postgres の driver (移行の C-7) を同じ口に差し込む。

この文書は口の芯 (C-1) の決まりを書く。呼ぶ側の置き換え (C-2〜C-5) は、この決まりに沿って進める。

## 1. 範囲

| C-1 で入れたもの | ファイル |
|---|---|
| 口の型 | `src/db/port/types.ts` |
| 口 (呼び出しの並べ方、トランザクションの始め方と終わり方、誤用の検査) | `src/db/port/db-port.ts`、`serial-turns.ts` |
| 長いトランザクションを作らない決まりとその検査 | `src/db/port/transaction-handle.ts` |
| エラー | `src/db/port/errors.ts` |
| better-sqlite3 の driver | `src/db/port/sqlite-driver.ts` |
| 移行の間の橋渡しの見張り | `src/db/port/sqlite-legacy-gate.ts` |
| 方言の吸収 (表の有無) | `src/db/port/schema-introspection.ts` |
| `openDb` の口の版 (`openDbPort`) | `src/db/index.ts` |
| migrator の口の版と、同期の版との共有部分 | `src/db/port-migrator.ts`、`src/db/migration-plan.ts`、`src/db/migrator.ts` |
| retention の芯 (掃除の手順・期限切れの SQL・最後の成功時刻) | `src/retention/retention-sweep.ts`、`retention-runtime.ts`、`src/db/retention-expiry-repo.ts`、`src/db/retention-state-repo.ts` |

本体と各 worker (chat・control・cost・workflow・glab-unity-hub) は `openDbPort` で DB を開く。
migration は口の上で当たる。呼ぶ側の大部分 (repo) はまだ同期のままで、§5 の橋渡しで同じ接続を使う。

## 2. 口の形

```ts
interface DbPort {
  kind: "sqlite" | "postgres";
  query<T>(sql, params?): Promise<T[]>;          // 行の配列
  exec(sql, params?): Promise<{ changes }>;       // 1 文 (DDL・更新・削除)
  transaction<T>(run: (tx) => Promise<T> | T, { mode?: "write" | "read", limits? }): Promise<T>;
  close(): Promise<void>;
  closed: boolean;
}
```

- SQL の置き場所は `?` (SQLite の書き方)。Postgres の driver は `$n` に直して渡す (C-7 で決める)。
- 値は `string | number | bigint | Buffer | null`。真偽値は渡さない (SQLite の表は 0/1 で持つ)。
- `transaction` の `write` は書き込みのロックを先に取る (SQLite の `BEGIN IMMEDIATE`)。`read` は同じスナップショットで読む (`BEGIN`)。
- `run` が投げたら rollback して投げ直す。commit に失敗したときも rollback する。
- 1 行だけ欲しいときは `queryOne(db, sql, params)`。

driver の形 (`DbDriver`) は `kind`・`singleConnection`・`query`・`exec`・`begin(mode)`・`close`。
`begin` が返す接続 (`DbDriverConnection`) は `query`・`exec`・`commit`・`rollback` と、任意の `verify` (driver に固有の決まり)・`release` (終わった後の片付け) を持つ。
`singleConnection` の driver (better-sqlite3) では、口が呼び出しを 1 本ずつに並べ、トランザクションの途中に別の呼び出しの SQL を割り込ませない。

## 3. 長いトランザクションを作らない決まり

書き込みのトランザクションは、SQLite では DB ファイル全体の書き込みロックを握り、better-sqlite3 では
その間イベントループも止まる。Postgres では開いている間 VACUUM が古い版を消せず、消したはずの本文が残る
(`spec/data/log-retention.md`)。決まりを呼ぶ側の注意に任せず、口が測って破る。

| 決まり | 既定 | 破ったとき |
|---|---|---|
| 始めてから終わるまで | 10 秒 (`maxDurationMs`) | `TransactionLimitError` (`duration`)、rollback |
| DB の操作と操作の間 | 2 秒 (`maxIdleMs`) | `TransactionLimitError` (`idle`)、rollback |
| SQLite: イベントループへ戻らない | — | `TransactionLimitError` (`yielded`)、rollback |
| 終わったトランザクションの口を使わない | — | `TransactionClosedError` |

- SQLite の driver の操作はすべて同期で終わるので、正しく書いたトランザクションはイベントループへ戻らない。
  開始時のマイクロタスクから `process.nextTick` を予約する。DB の Promise 列を抜けた後、満期のタイマーや I/O より前に印を付け、次の操作か終了時に止める。
  Postgres では往復のたびにイベントループへ戻るのでこの確かめ方は使えないが、SQLite で通るように直したトランザクションは、Postgres でも DB 以外を待たない短いトランザクションになる。
- トランザクションの中でしてよいのは、tx の `query`・`exec` と、その結果を使う同期の計算だけ。
  ネットワーク・ファイル・子プロセス・タイマー・別の口は、トランザクションの前か後に置く。
- 大きな掃除や書き直しは、1 つのトランザクションに詰めず、チャンクに割って 1 文ずつ (または小さなトランザクションごとに) 進める (retention の掃除はこの形。`src/retention/retention-sweep.ts`)。
- 上限を緩めてよいのは、サービスを始める前に走る起動時の migration だけ (`MIGRATION_TRANSACTION_LIMITS`: 1 つの migration ごとに 300 秒 / 60 秒)。ほかの呼び出しで `limits` を渡さない。

## 4. エラー

| エラー | 意味 |
|---|---|
| `DbPortMisuseError` | 口の使い方の誤り。トランザクションの中で外側の口 (`port.query` など) を使った、入れ子にした、閉じた口を使った、口のトランザクションが開いている間に生の接続を使った (§5)、1 つの接続に 2 つ目の口を付けた |
| `TransactionLimitError` | §3 の決まりを破った (`reason`: `duration`・`idle`・`yielded`)。rollback 済み |
| `TransactionClosedError` | 終わったトランザクションの口を使った |
| driver のエラー | SQL の失敗。そのまま投げる |

## 5. 移行の間の橋渡し

C-2〜C-5 が終わるまで、同期の repo と口が **同じ better-sqlite3 の接続** を使う (1 プロセスに接続は 1 本のまま)。

- 入口: `openDbPort(path)` が接続を開き、口を付け、口の上で migration を当てる。同期の repo へは
  `legacySqliteDatabase(port)` (または `currentDb()`) で同じ接続を渡す。**新しいコードでこの 2 つを増やさない。** 呼ぶ側を口へ移したら、その呼び出しを消す。
- 同期の版 `openDb(path)`・`applyMigrations(db)`・`runMigrations(db, …)` は、テストと、まだ同期で開く経路のために残す。手順は口の版と同じ (§7)。
- 見張り (`sqlite-legacy-gate.ts`): 口のトランザクションは `BEGIN IMMEDIATE` を接続に張ったまま await を挟む。
  その間に同期の repo が同じ接続へ書くと、その書き込みは口のトランザクションの中に入り、口が rollback すると一緒に消える
  (better-sqlite3 の `db.transaction()` は SAVEPOINT になって黙って入れ子になる)。これを黙って起こさないよう、
  口のトランザクションが開いている間の接続の直接の呼び出し (`prepare` した文の `run`・`get`・`all`・`iterate`、`exec`、`pragma`、`transaction`) を `DbPortMisuseError` で止める。
  口のトランザクションが開いていないときは何もしない (同期の repo が自分で張る `db.transaction()` などの動きは変わらない)。
- 例外: SQLite に固有の凍結した migration (`up(db)`) は、口のトランザクションの中で `withSqliteNative(tx, fn)` を通して生の接続を同期で使う。ほかでは使わない。

- BEGIN の時機: SQLite の driver は口のトランザクションの `BEGIN` を、頼まれた場ではなくイベントループの新しい回 (`setImmediate`) の頭で出す。
  そこではマイクロタスクの列が空なので、トランザクションの間に走るのはそのトランザクションの続きと、それが起こしたものだけになる。
  頼まれた場で出していた C-1 の版では、先に口の読み取りを await していた別の処理の続きが、開いたトランザクションの間に同期の repo を呼んで見張りに止められた (C-2 で見つけて直した)。

§3 の `yielded` の検査があるので、口のトランザクションの間にタイマーやネットワークの続きから同期の repo が走ることは起きない
(起きたらトランザクションの側が失敗する)。残るのは、同じマイクロタスクの並びの中で別の処理が同期の repo を呼ぶ場合で、これを見張りが止める。
つまり **ひとまとまりの処理 (同じトランザクションに入る書き込み) は、まとめて口へ移す** 。半分だけ移すと見張りに止められる。

## 6. 方言

- 口の上の SQL は、両方の DB でそのまま通る書き方にする。書き方が分かれる所は `dialect.ts` の断片を使う (§15.1)。
- 表の有無は `hasTable(db, name)` (`schema-introspection.ts`) を使い、`sqlite_master` を呼ぶ側に書かない。Postgres の版は C-7 で足す (いまは黙って false を返さず投げる)。
- SQLite にしか無い後始末 (`PRAGMA wal_checkpoint`) は `port.kind === "sqlite"` のときだけ呼ぶ。Postgres の版 (VACUUM など) は C-8。

## 7. migration

- 手順 (同期の版と口の版で同じ。共有部分は `migration-plan.ts`):
  1. 当て済みの行をすべて checksum で確かめる。食い違えば何も当てずに止める。
  2. まだの migration を 1 つずつ、その台帳の行と一緒に短いトランザクション (`BEGIN IMMEDIATE`) で当てる。
     トランザクションの中で台帳を読み直し、別のプロセスが先に当てていれば飛ばす。
  3. `schema_meta` の `version` を進める。
- 前は全部の migration を 1 つのトランザクションで当てていた。1 つずつに区切ったので、途中で失敗すると、それより前の migration は当たったまま残る (失敗した migration とその台帳の行は rollback される)。次の起動で続きから当たる。
- SQLite の台帳 (凍結した番号付き migration) は `up(db)` (better-sqlite3) のまま持つ。口の版は `sqliteMigrationsOnPort` で `withSqliteNative` に包んで当てる。
- Postgres は新しい台帳を 1 から始める (移行の設計の決まり)。その migration は `PortMigration` (`up(tx)` で tx だけを使う) で書き、`migrateOnPort` で当てる。台帳の SQL は両方の方言で通る書き方にしてある。

## 8. 呼ぶ側を口へ移す手順 (C-2〜C-5)

1. repo のコンストラクタの引数を `DbQueryable` (`DbPort` か `DbTransaction`) にし、メソッドを `async` にする。`this.db.prepare(sql).run(...)` を `await this.db.exec(sql, [...])` に、`.get()` を `queryOne`、`.all()` を `query` にする。
2. `db.transaction(() => …)()` / `.immediate()` は `await port.transaction(async (tx) => …)` にし、中では tx だけを使う。トランザクションの中で DB 以外のものを待っていた所は、前か後へ出す (§3)。
3. 呼ぶ側を `await` に直す。同じトランザクションに入る書き込みはまとめて移す (§5)。
4. テストは `makeTestDbPort()` (`tests/helpers/db.ts`) で口を受け取る。準備と確かめの SQL は同じ接続の `db` を使ってよい (口のトランザクションの外なら見張りに止められない)。
5. 移し終えたら、その repo を作るための `legacySqliteDatabase` / `currentDb` の呼び出しを消す。

## 9. 移した範囲と、同期のまま残した所

C-3 (委託・control・cost) で口へ移したもの:

- 委託: `DelegationRepo` (テンプレ・run・キュー)。呼ぶ側 (委託の API・キュー・番人・見張り・auto-loop・bounty・taskflow・Discord の非同期の経路・定時の委託) も await に直した。
- control: `ControlJobsRepo` (止める仕事の列)。control-worker と本体の両方。
- cost: 使用量・上限の標本、日次の予算 (`cost-budget-repo`)、ワンショットの記録 (`cost_one_shot_calls`、保存期間の掃除を含む)。

同期の判定へ値を渡すために足した物:

- `CostBlockSnapshot`: 日次の予算で止めているかを、決まった間隔 (15 秒) で DB から読み直して持つ。dispatcher・rule engine など同期で毎回確かめる側はこの写しを見る。API の応答のようにその場の値が要る所は `CostUsageTracker.status()` を await する。

次の段まで同期のまま残した所 (仮の口。その段で消す):

| 仮の口 | 使う所 | 消す段 |
|---|---|---|
| `DelegationRunSyncReader` (`delegation_runs` の同期の読み取り) | チャットの読みモデル、依頼窓口 (desk) のカード、Discord の `routeEvent` の同期の判定 | C-4 (2 本目で消した。§11) |
| `insertChatMessage` (`src/db/chat-message-insert.ts`、`chat_messages` への非同期の挿入) | 巡回の投稿を run の確定 (`RuleRunsRepo.commitChat`) と同じトランザクションで書く。`ChatRepo` 本体は同期のまま | C-4 (2 本目で消した。`new ChatRepo(tx).insert` に寄せた) |
| 巡回の `legacyDb` (`buildPatrolRuntime` の引数) | 反応 (`chat_message_reactions`) と Discord の投稿の対応 (`discord_message_map`) の同期の repo | C-4 (2 本目で消した) |

組織キーの予算 (`src/org-budget/*`、`BEGIN IMMEDIATE` の予約) は C-3 では移さない (F18 の B12 の前半で移した。§14)。

C-5 の 1 本目 (rules・knowledge と、同じトランザクションに入る周り) で口へ移したもの:

- ルールと巡回: `RulesRepo`・`RuleRunsRepo`・`RuleConversationsRepo`・`RuleServiceEventsRepo`・`RuleVersionsRepo`・`PatrolLearningRepo`・`HarnessRulesRepo`・`SubsidiaryPatrolDefaultsRepo`・`SkillsRepo`。
  巡回の 1 周 (patrol-cycle)・学習 (patrol-learning-loop)・ルールの API も await に直した。
- 知識: `ChatKnowledgeRepo`・`NotionMapRepo`・`NotionMapRootsRepo`、ナレッジ検索の corpus・要求の台帳・タグの台帳。
  チームの相談への回答の手元資料 (`readDiscussionLocalMaterial`) もこの口で読む。
- Agent の指令: `SqliteAgentInstructionStore` と kaizen の台帳 (`createKaizenStore`)。指令の登録と同じトランザクションで書く行は
  `InstructionService.registerOnce` の `onRegistered`、または `registerInTransaction` で書く。指令の出来事はコミットの後に流す。
- Conflux: `ConfluxRepository`・`MergeReturnRepository`。merge return の受付 (記録・build の予約・指令の登録) を 1 つのトランザクションで書く。
- 定期の仕事: `startSupervisedInterval` は前の回 (Promise を返す tick) が終わっていなければ次の回を飛ばす (同期から非同期に変わった仕事が重ならないように)。

C-5 の 2 本目 (management・daily・team の周り) で口へ移したもの:

- management: `ManagementRepository`・`CircuitBreakerRepository`、`ManagementService`・`CircuitBreakerService`・dispatcher・
  状態の写し (status-snapshot、dots-status)。dispatcher の tick は非同期にし、前の回が終わっていなければ次の回を飛ばす。
  遮断器は `on(tx)` で呼ぶ側のトランザクションに乗る。merge return の受付は遮断器を同じトランザクションの中で読み直す
  (1 本目で前へ出していた読み取りを戻した)。
- デイリーゴール: `DailyGoalRepository`・`DailyGoalDayRepository`・`DailyGoalDraftRepository`・`DailyGoalAlertRepository`、
  use case (確認・締め・通知・受付) と Discord の受け口 (`DailyGoalSurfacePort`)。
- 日報: `DayReportsRepo` (scheduler・API・チャットの日報の経路)。
- チーム: `TeamMetricsRepo`、ロールの付け外しの監査 (`createTeamRoleAssignmentAudit`)、チームの相談の
  `DiscussionFacilitationRepository`・`DiscussionDailyRepository`・回答の受付 (`discussionAnswerRepository`)・リンクの写し。
- スプリントの対話: `SprintDialoguesRepository` (Discord の配達・受付・相談の列・管制カードの API)。
  Discord の受信の振り分け (`handlesMessage`) は同期のまま決めるため、対話のスレッドの一覧を配達の周期 (3 秒) で読み直して持つ。

初回の利用で作る表 (constructor で DDL を流していた repo) は `lazySchema` (`src/db/port/lazy-schema.ts`) で最初の読み書きの前に
1 回だけ流す。列の有無は `columnNames` (`schema-introspection.ts`) で調べる。DDL は C-7 で migration 181 へ移した (§15.7)。
better-sqlite3 の名前付きの引数 (`@name`) で書いていた SQL は `?` に直し、引数は `argsOf` (`src/db/port/named-args.ts`) で並べる。

C-5 の 2 本目でまだ同期のまま残した所: `TeamsRepo`・`StaffRepo`・`DepartmentsRepo`。Discord の bot (C-2 と同じファイル) の
同期の判定 (権限・承認者の名簿・部署の表示) から多く呼ばれるため、C-2 が入ってから C-5 の 3 本目で移す。

C-5 の 3 本目 (注入元と taskflow の状態) で口へ移したもの:

- 注入元: `MajorInjectRepo`・`MajorInjectHistoryRepo`・`InjectManualsRepo`、テンプレ本文の読み書き (`DelegationTemplatePromptRepo`。
  仮の口 `DelegationTemplatePromptSyncStore` を置き換えた)。本文の書き換えと編集履歴は口の 1 つのトランザクションで書く。
  委託の組み立て (`MajorInjectEditor.resolve`) は同期のまま読むため、上書きの写しを持つ。写しは起動時に読み、自分の書き込みの
  コミットの後に直し、別のプロセス (chat-worker・workflow-worker) の書き込みは決まった間隔 (15 秒) で読み直して拾う。
- taskflow の状態: `TaskflowStateStore` と run の終わりの判定 (`isDelegationRunOver`)。受け入れ (`claimActioExecution`) は
  トランザクションを使わず、前の run を条件にした 1 文の UPDATE で決める (読んだ後に別の run が入れば 0 行になり負ける)。
  run の「終わった」は戻らないので、判定と UPDATE の間に挟まる変化で誤って引き継ぐことはない。
  状態の写しの照合 (`StatusReconcilePorts`) も非同期にした。

C-5 の 3 本目でまだ同期のまま残した所:

- `ActioTriageRepository`: 提案のカードの確保と回答の記録が、Discord の質問の行 (`questions`、C-4) と 1 つの同期のトランザクションに入る。
  C-4 で質問の repo を移すときに一緒に移す。(C-4 の 2 本目で移した。§11)

C-5 の 4 本目 (project code の登録) で口へ移したもの:

- `ProjectCodesRepo` と改名の履歴 (`recordProjectCodeRename`)。読み取りは同期の判定 (Discord・Slack・session・forum の解決など)
  から多く呼ばれるため、表の写しから同期で返す。写しは起動時に読み (`ready`)、自分の書き込みのコミットの後に読み直し、
  別のプロセスの書き込みは chat-worker・workflow-worker が決まった間隔 (15 秒) で読み直して拾う。読み直しには順番を付け、
  先に始めた遅い読み直しが後の結果を上書きしない。書き込み (core の API だけ) と衝突の検査は口のトランザクションで DB を読んで決める。
  Discord の bot は起動の流れが作った repo を受け取り、別の写しを持たない。

C-5 の 4 本目でまだ同期のまま残した所:

- `AdminState`・設定 (`SettingsStore`、`schema_meta` の行): 4 つのプロセスが読み書きし、読んで書き戻す同期のトランザクションが
  C-4 の範囲 (federation の受け口の設定、Discord のチームの AI 依頼。後者は依頼窓口の同期の repo と同じトランザクション) にある。
  写しで返す形では別のプロセスとの排他が崩れるため、C-4 で呼ぶ側を async にするときに一緒に移す。
  (C-4 の 1 本目で移した。§11)
- `TeamsRepo`・`StaffRepo`・`DepartmentsRepo`: 2 本目に書いたとおり C-2 の後 (5 本目で移した)。

C-5 の 5 本目 (チーム・名簿・部署と、C-2 が残した読み取りと隙間) で口へ移したもの:

- `TeamsRepo`・`StaffRepo`・`DepartmentsRepo`。読んで確かめてから書く所 (一時停止・作成・更新・repo の割り当てと付け替え・
  名簿の登録と更新・部署の既定と廃止) は `inWriteTransaction` で 1 つの書き込みのトランザクションにした。
  呼ぶ側 (API・サービス・chat-worker・Discord の bot と各面・相談・委託の組み立て・PR のマージの認可・conflux の利用者の確認) も
  await に直した。
- capability の可否: 役職は可否に効かない (`converse` の最低の役職は staff、未登録も staff 相当。それ以外は持ち主だけ)。
  同期で決める述語 (Discord・Slack の入口、PowerShell) は名簿を読まない `decideStaffCapability`・`isStaffCapabilityAllowed` を使い、
  監査に役職を残す所だけが `authorizeStaffCapability` を await する。持ち主でなくてよい capability の最低の役職が staff のままで
  あることはテストで確かめる。
- Discord の bot の同期の振り分け:
  - 自社のチームか (`teams.subsidiary_id` は作成の後に変わらない) は写し (`createTeamOwnershipSnapshot`) で答える。写しは起動時と
    guild の準備の時に読み、以後 5 秒ごとに読み直す (走っている間は次の回を飛ばす)。イベントの処理やカードの宛先のように
    await できる所は `ownsNow` で DB を読み直し、結果を写しへ入れる (作られたばかりのチームも取りこぼさない)。
  - チームの AI 依頼チャンネル (依頼窓口の受信の振り分け) は、チャンネルの一覧を 5 秒ごとに読み直して持つ。受け持つかの最後の判断は
    DB を読んで行う。
- 管制カードの人間待ちの出所: active なセッションの metadata を口から読む (`activeSessions`)。
- 管制の片付けと分類が読む委託の管理の値 (親が run の終わりを受け取ったか・親が待っている run・常駐の子か) を口から読む
  (`parentReceivedRunTerminal` ほか)。
- 委託キューの払い出し: 枠の占有数 (子セッションの生死を含む) を、払い出しと同じ書き込みのトランザクションの中で数える
  (`claimNextQueuedRun` の `activeCount` に関数を渡す)。数えてから払い出すまでの隙間が無くなった。
- taskflow の受け入れ (`claimActioExecution`): 前の run の読み取り・終わりの判定・書き込みを 1 つの書き込みのトランザクションで行う。
  終わりの判定 (`isDelegationRunOver`) は渡された tx の上で読む。

C-5 の 5 本目でまだ同期のまま残した所:

- Discord のチームの面の生の SQL (`team-provision`・`team-discussion` の振り分け・`team-retire-empty`・`team-management-access` の
  名簿の読み取り) と、連合の設定の写し (`federation/config-snapshot`) の名簿の読み取り: Discord・連合の同期の経路の中にあるので C-4。
  (連合の設定の写しは C-4 の 1 本目、チームの面は 4 本目で移した。§11)
- 管制カードの持ち主の判定 (`card-owner-sessions`) とセッションの終わりの判定 (`control-cards/runtime` の `sessionEnded`)、
  進捗の読み取り (`control-session/session-progress-reader`): 管制カードの表 (`ControlCardsRepository`) と一緒に移す。
  (§13.3 で移した)
- `SubsidiaryRepo`・`UseCasesRepo` などチーム・部署の周りの同期の repo (部署の作成の検査や相談の判定から同期で読む)。
  (`UseCasesRepo` は §13.2、`SubsidiaryRepo` は §13.3 で移した)

移行の間の注意: 同期の repo は、別の処理の口のトランザクションが開いている間に呼ぶと見張りに止められる (§5)。

## 10. C-2 (セッション系) で移したもの

口へ移した repo (コンストラクタは `DbQueryable`、メソッドは async):

| repo | 表 |
|---|---|
| `SessionsRepo` | `sessions`・`session_events`・`session_reports` (読み直して書く所は `transaction()` / `updateMetadata()` で 1 つの書き込みのトランザクション) |
| `SessionMessagesRepo`・`SessionMessageReadsRepo`・`makeSessionMessageDeliveryRepo` | `session_messages`・既読・配送 |
| `SessionTaskRecordsRepo` | `session_task_records` |
| `EscalationRepo` | `escalation_events` と `sessions.escalation_mode` (セッションの状態として C-2 に入れた) |
| `TranscriptLogsRepo` | `transcript_logs` (書き込みの列は従来どおり。`flushSync` は無くなり `flush()` を await する) |

- 書き換えと読み直しを分けると間に別の書き込みが挟まる所 (`ws_clients` の増減など) は、1 文の `RETURNING` にした。
- `inWriteTransaction(db, run)` (`src/db/port/write-transaction.ts`): repo のメソッドが、口なら書き込みのトランザクションを開き、呼ぶ側の書き込みのトランザクションの口ならその中で行う。
- 型 `Awaitable<T>` (`src/shared/awaitable.ts`): 呼ぶ側へ値を渡す口 (ports) の型を `T | Promise<T>` に広げ、同期の偽物 (テスト) もそのまま渡せるようにした。

呼ぶ側を非同期にするときに踏んだ落とし穴と、その形:

- Promise を値として使う (`if (repo.findSession(id))`、`c.json({ count: repo.count() })`、`array.filter(async …)`) は型で止まらないことがある。真偽・比較・JSON の値・配列の述語に渡す前に await する。
- `void` を返す口に async 関数を渡すと、待たれずに失敗が消える。口の型を `void | Promise<void>` に広げて呼ぶ側で await するか、待てない所 (イベントの購読など) では `.catch` で記録する。`eventBus.emit` は購読側が返した Promise の reject を記録して握る。
- イベントの購読が async になると、同じセッションの event の投影の順が崩れる。`SessionMessageService` はセッションごとの待ち行列で 1 件ずつ投影する。
- 周期の処理 (setInterval) が DB を待つ間に次の回が重なる。走っている間は次の回を飛ばす (または 1 回にまとめる)。
- 同期の legacy トランザクション (desk の受付) の中では await できない。必要な値 (常駐の空き・席の数・セッションの状態) を前に読んでから同期のトランザクションへ入る。委託キューの claim と taskflow の受け入れは C-5 の 5 本目で口のトランザクションの中へ入れた (§9)。
- `updateMetadata(id, update)` の `update` はトランザクションの中で後から走る。結果を変数に受けて読む所は、呼び出しを await してから読む。
- WS の接続: 確認と `ws_clients` の加算を待つ間に socket が切れうる。`error` の受け手と切断の検知は await の前に同期で付け、加算の後に切れていたら減算を戻す。
- 「確かめてから印を付ける」が await をまたぐと、並んだ 2 つの依頼が両方通る。印 (進行中の集合・走っている Promise の表) は最初の await の前に付ける (セッションの継承、起動ポリシーの点検)。
- `eventBus.emit` は購読側を待たずに返る。購読側の結果を確かめるテストや停止前の片付けは `eventBus.whenIdle()` で待つ。購読側は待たせたい Promise を `void` で捨てずに返す。

同期のまま残した所 (次の段で移す):

- セッション系の表を生の SQL で読む所: pending-question のライフサイクル (C-4 の 2 本目で移した)、個人データの repo (C-4 の 4 本目で移した)。いずれも口のトランザクションの外で同期に読む。conflux・委託の管理の読み取りと管制カードの human-wait の読み取りは C-5 の 5 本目で口へ移した (§9)。
- `discord_session_channels` などチャットの表 (C-4)。セッションの終了と一緒に書く所だけ、口の helper (`endDiscordSessionChannelsOn`) で同じトランザクションに入れた。
- 組織キーの予算 (`src/org-budget/*`) は移さない (F18 の B12 の前半で移した。§14)。

## 11. C-4 (チャット・Discord・Slack・federation・privacy) で移したもの

### 1 本目: 設定の表・依頼窓口・federation

設定の表 (`schema_meta`・`discord_config`・`slack_config`) を口へ移した (`src/db/kv-config-table.ts`)。

- 4 つのプロセス (core・chat-worker・workflow-worker・cost-worker) が読み書きし、読み取りは同期の判定から多く呼ばれる。
  同期の読み取り (`get`・`all`) は口ごとに表ごと 1 つの写しから返す。写しは起動時に読み (`ready`)、自分の書き込みは書いた後に当て、
  別のプロセスの書き込みは `startKvConfigRefresh` の間隔 (5 秒) で読み直して拾う。4 つのプロセスとも起動の流れで読み直しを始める。
- 書き込み・比較して書く (`compareAndSwap`)・読んで書き戻す更新は DB で行う。読んで書き戻す所と CAS の前の読み取りは
  写しではなく `read(key)` (DB) を使う。古い写しで別のプロセスの書き込みを上書きしないため。
- 設定の表と別の表を 1 つのトランザクションで書くときは `kvConfigTransaction(port, run)` で開く。中で `on(tx)` から書いた値は
  コミットの後に写しへ当て、rollback されたら当てない。
- `SettingsStore` は `PortSettingsStore` (口) と `MemorySettingsStore` (テスト・同期の偽物の置き換え) になり、`SqliteSettingsStore` は消した。
  `set`・`delete`・`transaction` は async。`AdminState` もこの口で読み書きする。設定の API の書き込み (`SettingsDbWriter.transaction`) は
  `schema_meta` と `discord_config`・`slack_config` を 1 つの書き込みのトランザクションで書く。
- Discord・Slack の接続設定、Discord の窓口・掲示 (chores・cloud・monitor・PR の列・bounty・muse など) の設定の書き込み、
  サービスの状態の選択、LINE と Discord の中継のトークン、control の当番 (`ControlHolderStore`) と終わったセッションの記録 (`ended-log`) を
  await の形に直した。

依頼窓口 (desk):

- `DeskRepository` を口へ移した。`transaction(run)` は書き込みのトランザクションを開き、`on(tx)` は呼ぶ側のトランザクションに乗る。
- legacy のトランザクションの前に読んでいた値をトランザクションの中で読み直す: プロジェクトの選択 (`selectProject`)・起動のやり直し
  (`retryLaunch`)・ルーティングの常駐の空き (`residentCapacity`) と席の数 (`slotCounter`) は、トランザクションの repo で読む。
- Discord のチームの AI 依頼は、依頼の受付 (`DeskService.submit(input, tx)`) と依頼の追跡の行 (`discord_config`) を
  `kvConfigTransaction` の 1 つのトランザクションで書く。
- dispatcher とルーティングの tick は非同期にし、前の回が終わっていなければ次の回を飛ばす。止めるときは走っている回を待つ。

federation:

- `FederationSitesRepo`: 一覧と 1 件の読み取りは表の写しから同期で返す (Discord の振り分けなど)。書くのは core だけで、
  自分の書き込みはコミットの後に写しへ当てる。死活の時刻 (`touchSeen`) は写しへ当てないので、表示の一覧は `listCurrent` で DB を読む。
  トークンの照合は DB の行で行う。
- `FederationOutboxRepo`、受け口の設定 (`listener-settings`)、拠点のプロジェクトの割り当て・活動の記録、セッションの写しの記録、
  拠点へのスレッドの記録 (`remote-thread-registry`) を await の形に直した。`FederationRuntime.ready` で写しを読み終えるのを待つ。
- 連合の設定の写し (`federation/config-snapshot`) の名簿の読み取り (`readHqStaffRoles`) も口から読む。

worker の lease: `WorkerLeaseHandle.stop()` は async にし、DB を閉じる前に待つ (手放す CAS が閉じた DB に当たらないように)。

### 2 本目: チャット・Discord の質問とセッションの中継・巡回

口へ移した repo:

| repo | 表 |
|---|---|
| `ChatRepo` | `chat_messages` |
| `makeDiscordSessionChannelsRepo` ほか `src/db/discord-repo.ts` の repo | `discord_session_channels` (改名の間隔を含む)・`discord_pending_questions`・`discord_message_map`・`chat_message_reactions` |
| `TriageRepository` (`src/taskflow/triage-repository.ts`) | `actio_triage_*` (表は `lazySchema` で作る) |
| pending-question のライフサイクル (`reconcilePendingQuestionLifecycle`) | `discord_pending_questions` と `sessions` の読み取り |

- 仮の口 `DelegationRunSyncReader`・`insertChatMessage`・巡回の `legacyDb` を消した (§9 の表)。巡回の投稿は
  `RuleRunsRepo.commitChat` の tx で `new ChatRepo(tx).insert` を呼ぶ。
- 質問の作成は `INSERT … RETURNING *` で行を受け取る。チャンネルの改名の間隔の確保 (`tryClaimRename`) は、前の改名からの経過を条件にした
  1 文の UPDATE で決める。質問の行への通知の追記は読み取りと書き込みを 1 つの書き込みのトランザクションで行う。
- 回答の記録 (`markAnswered`・`markAnsweredMulti`・`markAnsweredOther`) は「未回答で閉じていない」を条件にした UPDATE にし、0 行なら投げる。
  `answerPendingQuestion` は読んでから書くまでの間に別の回答が入った場合を 409 (`already_answered`) で返す。
- Actio の棚卸し (`TriageRepository`): カードの確保 (`claimCard`) と人間の判断 (`decide`) は口の書き込みのトランザクションを開き、
  渡す関数 (`createQuestion(tx)`・`recordAnswer(tx)`) で Discord の質問の行を同じトランザクションに書く。
- 質問のライフサイクルの見張り (`startQuestionLifecycleWatch`) は、走っている間に来た起こしを 1 回にまとめる。止めるときは走っている回を待つ (`idle`)。
- Discord の受信の振り分け (`handlesMessage`) は同期で決めるため、セッションの中継に割り当て済みのチャンネルの ID を
  5 秒ごとに読み直した写し (`src/discord/session-channel-ids.ts`) で答える。写しは古くなりうるので、チャットの中継 (`chat-relay-surface`) は
  転送の直前に DB で確かめ直し (`confirmSessionRelayChannel`)、割り当て済みなら転送しない。
- 同期で答える関数のうち、契約で包んだ純粋な判定 (`humanTodoQuestionLink` など) は同期のまま残し、呼ぶ側が必要な値を先に await して渡す。
  管制カードの行のリンク (`withSessionLinks`)・未回答の質問の有無 (`PendingQuestionProbe`)・チャンネルの解決 (`ChannelDirectory`) は Promise を返す。
- 管制の盤面の同期の読み取り (プロジェクトの割り当て・止まっているかの判定) は、リンクを付けない `board()` を使う。
- director の ask の束ね (`DirectorAskBridge`): カードの発行と回答の反映は裏で走らせ、失敗は warn に落とす。起動時の回収は `recovery`、
  裏の書き込みは `idle()` で待てる。

2 本目でまだ同期のまま残した所 (3 本目で移す): `chat_mutation_outbox`、PR の審査レポートの受領、Discord の試験の面の repo、
muse の試遊の中継、中継の滞留の repo (`relay-health/stall-repo`)、Discord のチームの面の生の SQL、Slack のセッションの中継の repo、
個人データの repo と `/v1/privacy`。

### 3 本目: Slack の中継・Discord の試験の面・中継の周りの台帳

口へ移した repo:

| repo | 表 |
|---|---|
| `makeSlackSessionChannelsRepo`・`makeSlackSessionThreadsRepo`・`makeSlackMessageMapRepo` | `slack_session_channels`・`slack_session_threads`・`slack_message_map` |
| `makeDiscordTestSurfacesRepo` | `discord_test_surfaces` (作成は `RETURNING *`) |
| `makeDiscordReviewReportReceiptsRepo` | `discord_review_report_receipts`・`discord_review_report_threads` (旧受領印の取り込みは 1 つの書き込みのトランザクション) |
| `ChatMutationOutboxRepo` | `chat_mutation_outbox` (chat-worker) |
| `SqliteMusePlaytestRelayStore` | `muse_playtest_relays` (告知の途中で止まった行の片付けは 1 つの書き込みのトランザクション) |
| `makeRelayStallRepo` | 中継の滞留の判定の読み取り (`discord_session_channels`・`session_messages`・配達の記録) |

- Slack のチャンネルの用意 (`SlackSessionChannelProvisioner.ensure`) は、DB を読む前に進行中の表へ入れる (並んだ 2 つの要求が両方チャンネルを作らないように)。
- Sessions Canvas の描画とチャンネルの振り分けは同期の関数のまま、セッションのチャンネルを先に読んで渡す。
- PR の出典のリンク (`resolveSessionSourceLinks`) が Slack のチャンネルの行を待たずに読んでいた所を直した。
- chat-worker の書き込みの退避 (`installChatMutationOutbox`) と muse の試遊の中継の周期は、前の回が終わっていなければ次の回を飛ばす。
  止めるときは走っている回を待つ (DB を閉じる前に)。
- 審査レポートの受領の台帳 (`ThreadReceiptLedger`)・中継の滞留の口 (`RelayStallRepo`)・muse の中継の見え方 (`viewOf`)・指令の履歴の注記 (`annotate`)・
  merge return の中継の読み取りは Promise を返す。

3 本目でまだ同期のまま残した所 (4 本目で移す): Discord のチームの面の生の SQL、個人データの repo と `/v1/privacy`。

### 4 本目: Discord のチームの面・個人データ

口へ移したもの:

| 所 | 表 |
|---|---|
| `ensureTeamDiscordLayout`・`retireEmptyTeamChannels` (`team-provision`・`team-retire-empty`) | `teams` の Discord カテゴリと設定・`team_surfaces` (カテゴリの保存と `subsidiary_id` の読み取りは 1 つの書き込みのトランザクション) |
| `discussionOwner`・`humanDiscussionOwner`・`collectTeamMessage`・`readTeamDiscussionHistory` | `team_surfaces`・`teams`・`team_discussion_messages` |
| `managementViewerIds`・`guildManagementViewerIds` (`team-management-access`) | `staff_members` |
| `PersonalDataRepo` (`/v1/privacy`・Discord の発言の削除への追随) | 個人データの表 (spec/data/log-retention.md §4) と `privacy_erasure_log` |
| `OrgBudgetPersonalDataRepo` | 組織キー予算の表の、人ごとの書き出しと削除 (`@name` の SQL は `argsOf` で `?` に並べた) |
| `exportConsultBlocksForPerson`・`eraseConsultBlocksForPerson` (`consult-requester-blocks-person.ts`) | 止めた依頼者の印の、人ごとの書き出しと削除 |

- 人単位の削除は、止めた依頼者の印と組織キー予算の表も含めて 1 つの書き込みのトランザクションで行う (途中で失敗したら何も変えない)。
  依頼者の HMAC はトランザクションの前に作る (トランザクションの中では DB しか待たない)。
- 組織キー予算の予約と照合 (`src/org-budget/*`) は移さない。移したのは `src/db/org-budget-personal-data-repo.ts` の人ごとの SQL だけ。
  止めた依頼者の印の照合・追加・期限での消去 (`ConsultRequesterBlocksRepo`) は同期のまま。(どちらも F18 の B12 の前半で移した。§14)
- 遅れて作られる表 (`knowledge_search_requests`) の有無は `hasTable` で調べる (`personal-data-sql.ts` の `tableExists` は消した)。
- Discord の受信でチームの議論の発言を記録する所 (`receiveTeamDiscussionPost`) は Gateway の受け手が同期なので、記録と Notion の回答の受付を
  裏で走らせ、失敗は warn に落とす。発言の削除への追随 (`followDeletedMessages`) も Promise を返し、失敗はログに落として投げない。
- チームの議論の配達の持ち主の判定 (`ownerOf`) は Promise を返してよい。

C-4 はこれで終わり。C-4 の範囲で同期のまま残した所 (C-5 以降・C-7 で扱う):

- 知識の流れの記事の受け箱 (Slack・Discord の `watchedChannels`・`createAutoArticleInbox`・`createRequestedArticleInbox`・`discordArticleFlow`・
  `startThreadDelivery`)。 (§13.1 で移した)
- Discord の bot が同期で開く、チャットの外の repo (`MeetingLinkStore`・`DirectorRepo`・`UseCasesRepo`・`RequesterProfilesRepo`・
  `PrivateConsultationsRepo`・`PrivateChannelsRepo`・`ConsultationPublicationsRepo`・`AutoLoopRepository`・`HideoutRepo`・
  `BountyReportersRepo`・`HarnessAuditRepo`)。 (§13.2 で移した)
- 組織キーの予算 (`src/org-budget/*`) と、止めた依頼者の印の照合 (`ConsultRequesterBlocksRepo`)。(F18 の B12 の前半で移した。§14)

## 12. C-6 (本体の DB とは別の SQLite) で移したもの

本体の `concordia.db` とは別の SQLite ファイル 4 つ (観測・AWS の実行の台帳・Colab の実行の台帳・GLab-UnityHub) を口へ載せた。
保存期間と人単位の削除は [データ保持](../data/log-retention.md) §8。

### 12.1 開き方 (`src/db/side-store/`)

- `openSideDb(name, migrations, { path })` (`side-db.ts`) が SQLite を口 (`createSqliteDbPort`) で開く。`secure_delete`・WAL・
  WAL の切り詰めの上限は本体と同じ値。`onlyIfExists` ならファイルが無いときに作らずに null を返す (掃除と人単位の削除が
  使っていない保管庫を作らないため)。`readOnly` は migration を当てない。
- 表は開いたときの `CREATE TABLE IF NOT EXISTS` ではなく、保管庫ごとの台帳 (`schema_migrations`・`schema_meta`) と指紋のある
  migration (`migrateOnPort`) で作る。migration は SQL の文の並び (`sqlMigration`) で書き、指紋は文の並びから作る。版 1 は
  前の開き方と同じ表 (`IF NOT EXISTS`) なので、既にあるファイルはそのまま台帳に載る。当てた版は凍結し、変えるときは版を足す。
- 保管庫の一覧 (`side-stores.ts`) に、置き場・作業ディレクトリの外か・読み書きするプロセス・Postgres のスキーマ名を持つ。

| 保管庫 | migration | Postgres のスキーマ |
| --- | --- | --- |
| 観測 | `src/cloud-observation/observation-db.ts` | `cc_cloud_observation` |
| AWS の実行の台帳 | `src/cloud-work/aws-journal-db.ts` | `cc_cloud_aws` |
| Colab の実行の台帳 | `src/cloud-work/colab-journal-db.ts` | `cc_cloud_colab` |
| GLab-UnityHub | `src/glab-unity-hub/adapters/hub-db.ts` | `cc_glab_unity_hub` |

### 12.2 Postgres へ移すとき (C-7) の決まり

- 同じ Postgres の別スキーマへ置く (移行の設計 D13)。台帳もスキーマごとに持つ。本体の DB と同じトランザクションで書く所は無い
  (観測の配達の対応は本体の `discord_config` にあり、観測の run が消えた後に本体の掃除が消す。2 つの DB をまたぐ
  トランザクションは使わない)。
- 観測の受け取りは本体とは別のサービス (`concordia-cloud-artifact`) で、ファイルは Cc の作業ディレクトリの外 (env
  `CONCORDIA_ARTIFACT_ROOT`) にある。Postgres の資格情報を配る先と、データを写す道具 (C-10) の対象に、このサービスと
  この置き場を含める。
- 観測の画像は BLOB (`observation_previews.bytes`) で持つ。Postgres では `bytea`。
- 観測と台帳の書き込みは `BEGIN IMMEDIATE` (口の `mode: "write"`) で直列にしている (同じ run の受け取りと回答が別のプロセスから
  来る)。Postgres では同じ直列化を行のロック (`SELECT … FOR UPDATE`) か助言ロックで作る。
- GLab-UnityHub は前は版を `PRAGMA user_version` (1) で持っていた。版 1 の migration は user_version が 1 より大きいファイルを
  知らない形として止める。Postgres では台帳だけで版を持つ。
- GLab-UnityHub の時刻は ISO 8601 の文字列 (`toISOString` の 24 文字、UTC) で持ち、文字列の大小で比べる。書く値は
  `canonicalIso` で形を確かめる。Postgres へ移すときは `timestamptz` に変え、比較を時刻の比較にする (形の違う文字列を
  混ぜると比較が崩れるため、移す前に全行が正規形か確かめる)。
- 観測と台帳の時刻は ms の整数。

### 12.3 呼ぶ側

- `ObservationStore.open(root, readOnly)`・`AwsJournal`・`ColabJournal`・`SqliteGlabUnityStore` の読み書きは async になった。
  GLab の監査 (`AuditLog.record`) は同期のまま呼べるよう、書き込みを直列の待ち行列に積む (`flushAudit()` で待つ。止めるときと
  閉じるときに待つ)。
- GLab の `TokenStore`・`SpecDraftStore`・`CalliopeStore` の口は async。トークンの失効の見回りは前の回が終わるまで次の回を飛ばす。

### 12.4 本体の DB を口を通さずに開いている所

| 所 | 扱い |
| --- | --- |
| Slack のナレッジ処理の worker (`src/knowledge-flow/local-worker.ts`) | 口で開く (`openExistingDbPort`。§13.1) |
| Actio 同期の移行の道具 (`src/developer-tools/actio-sync-migration/legacy-state.ts`) | 口で開く (`openExistingDbPort`。`secure_delete` は口が付ける。§13.5) |
| 同じ道具の読み取り (`sources.ts`) | 口で読み取り専用に開く (`openExistingDbPort(path, { readOnly: true })`。§13.5) |
| 旧い Excubitor の表を落とす道具 (`src/drop-obsolete-excubitor.ts`) | 消すとき (`--apply`) は `secure_delete` を付けた。SQLite だけの一回きりの道具なので Postgres の版は作らない |
| AGY の使用量の読み取り (`src/cost/agy-usage-sqlite-worker.ts`) | 本体の DB ではない (外のツールの DB を読み取り専用で読む)。対象外 |


## 13. C-5 の残り (C-7 の前提)

C-2〜C-6 の後に同期のまま残った repo を口へ移す。組織キーの予算 (`src/org-budget/*`、止めた依頼者の印の照合・追加・期限の消去、
`BEGIN IMMEDIATE` の予約) は別の作業で移した (§14)。

同期の判定へ値を渡す写しは `src/db/port/ordered-snapshot.ts` の部品で作る。読み直しに順番を付け (`orderedRefresh`。先に始めた遅い
読み直しが後の結果を上書きしない)、定期の読み直し (`startSnapshotRefresh`) は前の回が終わっていなければ次の回を飛ばし、
止めるときは走っている回を待つ。

### 13.1 知識の流れ

- `src/knowledge-flow/` の部品 (記事の受け箱・台帳・判断・スレッドへの返信・採用資料・Memoria への公開・レビューの画面・worker) と
  Slack・Discord の受け口 (`discordArticleFlow`) を口へ移した。受付 (記事・受付・受付の返信)・判断 (`decide`)・分析の結果の記録は
  それぞれ 1 つの書き込みのトランザクション。受付の返信の番号は `INSERT … RETURNING rowid` で受け取る。
- 監視先と自動受付の設定 (`watchedChannels`) は口ごとに 1 つの写し。Slack・Discord の受信の振り分けは写しで同期に答える。
  写しは作ったときに読み (`ready`)、自分の書き込みの後に読み直し、別のプロセス (core の API・Discord の bot・chat-worker の Slack の bot)
  の書き込みは bot が動いている間 5 秒ごとに読み直して拾う。
- 表は初回の利用で作る (C-7 で migration 181 へ移した。§15.7)。Slack・Discord の bot は起動時に台帳の表を用意する (`initializeLedger`)。
- ナレッジ処理の worker (`local-worker.ts`) は本体が作った DB を `openExistingDbPort` で開く (migration は当てない。
  `secure_delete`・WAL の上限・`busy_timeout` は本体と同じ)。

### 13.2 Discord の bot が開くチャットの外の repo

- `MeetingLinkStore`・`DirectorRepo`・`UseCasesRepo`・`RequesterProfilesRepo`・`PrivateConsultationsRepo`・`PrivateChannelsRepo`・
  `ConsultationPublicationsRepo`・`AutoLoopRepository`・`HideoutRepo`・`BountyReportersRepo`・`HarnessAuditRepo` を口へ移した。
  core・chat-worker・workflow-worker と Discord の bot は同じ口 (`dbPort`) で作る。
- まとめて書く所は 1 つの書き込みのトランザクションにした: 会議のリンクの発行と引き換え、Director の pending question の割り当て、
  バグ報告者の作成・公開名の更新 (`findOrCreate`・`setPublicName`)、自動ループの状態の更新。表は初回の利用で作る
  (`MeetingLinkStore`・`AutoLoopRepository`。C-7 で migration 181 へ移した。§15.7)。
- それらを使う service と port (相談・公開候補・ユースケース・依頼者メモ・バグ報告・Director・ドライブの受け渡し・情報保護の記録・
  部署のユースケースの検証・起動の前提データ・プロジェクトを持たない相談の判定・プライベートチャンネル) は Promise を返す。
  ドライブのフォルダの結び付けの判断 (`decideDriveFolderLink`) は純粋な判断のまま残し、結び付け先の相談者は呼ぶ側が先に読む。
- Director の質問への回答の反映 (回答の記録・未回答の確認・step の再開) は DB を待つようになったので、bridge の中で 1 つずつ行う
  (同じ束への回答が重なって、確認と再開が入れ違わないため)。
- 隠れ家の部屋の判定 (`HideoutRepo.isChannel`) は Discord の受信の振り分けが同期で使うので写しで答える。写しは bot の起動時に
  読み終えてから受信を始め、自分の書き込み (作成・チャンネルの割り当て) の後に当て、別のプロセスの書き込みは 5 秒ごとに読み直す。
  部屋は消さないので、写しへは足すだけにする (読み直しの読み取りより後の自分の書き込みを消さない)。

### 13.3 管制のカード・管制のまとめ・インボックス・子会社・相談の受付の控え

- 管制のカード (`ControlCardsRepository`・カードの持ち主のセッション・カードの作成と同期・見回り・人間の指示のカード・改善のカード)、
  管制のまとめ (`ControlBoardRepo`・セッションの進み具合の読み取り)、インボックス (`inbox/read-model.ts`・`pending-plans.ts`・知らせ)、
  `SubsidiaryRepo`、相談の受付の控え (`ConsultIntakeVouchersRepo`) を口へ移した。
- カードの同期 (`syncCards`) は、開いているカードのセッションが終わったかどうかを先に読み、同期の計画 (`planCardSync`) は純粋な判断の
  まま残した。計画に沿った書き込み (カードを開く・閉じる・印を付ける) は 1 つの書き込みのトランザクション。人間の指示のカードも
  依頼ごとの「探す → 開く」を 1 つのトランザクションにし、知らせはトランザクションの後に送る。
- `SubsidiaryRepo` のまとめて書く所 (配送先の置き換え・削除・関係プロジェクトの設定・プロジェクトの付け替え・既定の委任) は
  1 つの書き込みのトランザクション。既定の委任は、委任があるかをトランザクションの中で確かめる。
- 子会社を読む口 (規則の持ち主・巡回の持ち主の稼働と guild・部署の所属・バグ報告の範囲・配送先・Conflux の組織・費用の画面・
  組織キー予算の会社の一覧・desk の受付) は Promise を返す。組織キー予算は会社の一覧と名前を予約や印のトランザクションの前に
  読む (トランザクションの中で別の repo を待たない)。
- 質問カードへのリンク (`humanTodoQuestionLink`) は純粋な組み立てのまま残し、子会社の guild は呼ぶ側が先に読む。
- 子会社の Bot の担当プロジェクト (起動範囲・試験の掲載範囲の判定) は同期で答えるので、Bot ごとの写し
  (`SubsidiaryProjectScopeSnapshot`) で答える。Bot の起動の前に読み終え、動いている間 15 秒ごとに読み直し、Bot を止めると読み直しも
  止める。WebUI での設定の変更は次の読み直しで効く。接続する guild は Bot の起動で決まるので、起動時に読んだ行のものを使う。
- 相談の受付の控えは、Discord の受付 (フォーラム・スラッシュコマンド・個別相談) が bot の口で作り、相談 API の起動 (core) が
  注入された repo で 1 回だけ使う (使った印を付けられた要求だけが通る)。`currentDb()` で開いていた所は無くなった。

### 13.4 タスクの待ち行列・プロセス・統計・PR の記録・Web Push・モデルの一覧と役割・委託の sidecar・Revisor と GitHub の設定・LINE のトークの紐付け・テストの交通整備

- `TasksRepo`・`ProcessesRepo`・`StatsRepo`・`PrRecordsRepo`・`WebPushRepo`・`ModelCatalogRepo`・`ModelRoleRepo`・委託の sidecar の
  記録 (`records-repo`・`lifecycle-repo`)・`TestingClaimsRepo`・LINE のトークの紐付け (`SqliteLineTalkLinkStore`) を口へ移した。
- 読んでから書く所は 1 つの書き込みのトランザクションにした: 待ち行列の取り出し (`pull`)・再試行への戻し・種類ごとの破棄、
  PR の記録の統計からの更新と突き合わせ、モデルの一覧の追加と更新、役割の採用 (`adopt`) と日ごとの担当の取得 (`claim`)、
  sidecar の予約と結果、テストの交通整備の宣言 (`claim`)、LINE の紐付けと既定の相手。役割の採用に合わせてテンプレートの
  モデルを書き換える処理 (`followRoleModels`) は、採用と同じトランザクションの中で行う。
- `lastInsertRowid` で id を得ていた所は `INSERT … RETURNING *` にした。
- Revisor と GitHub の設定 (`revisor_config`・`github_config`) は kv の写し (`kvConfigTable`) に載せた。読み取りは写しから同期で返し、
  書き込みは DB に行ってから写しへ当てる。本体と chat-worker は写しを読み終えてから使い始める。旧い平文の webhook secret を
  暗号化して置き直す所は、読み取りを同期のまま保つため裏で行い、その間に値が変わっていれば置き直さない (`compareAndSwap`)。
- 役割からモデルへの対応表 (`createRoleMapSource`) と PR の待ち行列 (`buildPrQueue`) は Promise を返す。LINE の webhook の
  振り分けは同期の判断のまま残し、届いたトークの紐付けを先に読んでから振り分ける。
- Web Push の送り手 (`WebPushService`) は購読を読み終えてから作る (`WebPushService.create`)。
- 同期のまま残したもの: 意思決定の記録 (`@ludiars/blackbox` の `makeSqliteBlackBox`・規則の置き場・判断の台帳) は外部の
  ライブラリの同期のインタフェースなので、委託の effort・ハーネスの判断・完了の判断・判断の索引は従来の DB のまま。C-7 の前に
  ライブラリ側に非同期の置き場が要る。DB の保守 (夜間の VACUUM・WAL の見張り) は DB のファイルそのものを扱うので口の外。

### 13.5 残りの repo (通知・GitHub・確認・訂正・ドメインレビュー・相談の受付・バグ報奨・監査・AI ノート・会話・雑務・計測・代替のタスク・試験の依頼・日報の材料・配備の台帳)

- `WalksRepo`・`InboxNoticeRepo`・`InboxItemStateRepo`・`GithubActorsRepo`・`GithubIssueRunsRepo`・`ConfirmRunsRepo`・
  `UseCaseCorrectionsRepo`・`DomainReviewRepo`・`ConsultationIntakesRepo`・`BountyReportsRepo`・`BountyEventsRepo`・PowerShell の監査・
  AI ノートの公開 (`SqlitePublicationStore`)・管制の会話 (`ConversationRepo`)・雑務 (`ChoresRepository`)・計測 (`metrics/store.ts`)・
  代替のタスク (`fallback-tasks/repository.ts`)・道具の試験の依頼 (`ToolTestJobs`)・改善の日報の材料 (`kaizen-facts`)・メールの巡回の
  記録・プレイテストの配送の証跡・バグ報奨の PR の照合・チームの議論の添付・配備の台帳 (リリースの公開・サービスの配備・
  パッケージの更新・プロジェクトの作成)・ログの書庫 (`log-archive.ts`) を口へ移した。
- 読んでから書く所は 1 つの書き込みのトランザクションにした: 受信箱の項目の掃除、GitHub の issue の実行の作成、確認の実行の
  作成と状態の更新、訂正の更新、ドメインレビューの回答の記録・ノートの配送の取得と保存、バグ報奨の報告と状態の更新、
  AI ノートの配送先の置き換えと待ち行列への追加、雑務の受付と取り出し、代替のタスクの作成と更新。会話の repo は
  `transaction(fn)` で tx に結んだ repo を渡す (中で別の repo や外の処理を待たない)。
- 表を作る repo (`ChoresRepository`・`ToolTestJobs`) は `static open(db)` で表を用意してから使う (C-7 で migration 181 へ移した。§15.7)。
  試験の依頼の重複は `INSERT … ON CONFLICT DO NOTHING` で避け、競合したら読み直す。
- 重複の鎖をたどる判定 (`triage-result`) は同期の判断のまま残し、鎖の行は呼ぶ側が先に読む (`prefetchDuplicateChain`)。
- それらを使う port (バグ報奨の台帳・イベント・報告・訂正・AI ノートの公開・配送の持ち主の確認・受信箱・巡回・相談の記録・
  自分の配備・GitHub の配送と担当者・改善の日報・起動の文脈) は Promise か `Awaitable` を返し、呼ぶ側は待つ。API の返答も
  読み終えてから返す (待ち忘れは `check-promise-values` の点検で拾った)。
- Actio 同期の移行の道具 (`legacy-state.ts`・`sources.ts`) は口で開く。参照の置き換え (行の確認・行き先の有無・置き換え) は
  1 つの書き込みのトランザクション。
- 起動の判断の Augur の契約 (`answer-local.contract.ts`) は同期の観察なので DB を読まず、設定の形だけを確かめる。

### 13.6 口の外に残したもの (C-5 の終わりの確認)

`legacySqliteDatabase`・`currentDb(`・`from "better-sqlite3"`・`.prepare(` を `src/` (テストを除く) で検索し、残りは次だけになった。

| 所 | 理由 |
| --- | --- |
| migration (`schema.ts`・`migrator.ts`・`migration-ledger.ts`・`*-migration.ts`・`taskflow-*-instructions.ts`・`project-notification-seed.ts`・`retired-personal-usage-purge.ts`・`obsolete-excubitor-cleanup.ts`) | 起動の前に同期で当てる (§7)。C-7 で Postgres の migration へ |
| migration の Augur の契約 (`control-card-desk-schema.contract.ts`・`template-model-roles-migration.contract.ts`) | 同期の観察。migration と一緒に C-7 で |
| 意思決定の記録 (`delegation/effort-blackbox.ts`・`harness/blackbox-engine.ts`・`harness/blackbox-decision-index.ts`・`taskflow/completion-blackbox.ts`)、それに渡す `db` (core・chat-worker・workflow-worker・`taskflow/runtime.ts`) | `@ludiars/blackbox` の同期のインタフェース。C-7 の前にライブラリ側に非同期の置き場が要る (§13.4) |
| DB の保守 (`nightly-vacuum.ts`・`wal-guard.ts`) | DB のファイルそのものを扱う |
| 口の実装 (`port/sqlite-driver.ts`・`port/sqlite-legacy-gate.ts`・`db/index.ts`) | 口そのもの |
| 本体の DB とは別の SQLite (`side-store/side-db.ts`)・AGY の使用量 (`cost/agy-usage-sqlite-worker.ts`) | 本体の DB ではない (§12) |
| 旧い Excubitor の表を落とす道具 (`drop-obsolete-excubitor.ts`) | SQLite だけの一回きりの道具 (§12.4) |

C-7 で気を付けること: ログの書庫と PowerShell の監査は並びに `rowid` を使う (C-7 では Postgres の baseline に `rowid` の列を足した。§15.7)。改善の日報の材料は
SQLite の関数 (`json_each` など) を使う。表を初回の利用で作る repo (§13.1・§13.2・§13.5) は migration へ移す。

## 14. 組織キーの予算 (F18 の B12 の前半) で移したもの

組織キー予算 ([組織キー予算](../feature/org-key-budget.md)) の保存・管理・見回り・掃除と、止めた依頼者の印を口へ移した。
`src/org-budget/` と `src/retention/` に better-sqlite3 の接続を受け取る所は無くなった (`budget-dependencies.test.ts` で確かめる)。

| 所 | 中身 |
|---|---|
| `OrgBudgetConfigRepo`・`OrgBudgetHmacKeysRepo`・`OrgBudgetPeopleRepo`・`OrgBudgetUsageRepo`・`OrgBudgetLedgerRepo`・`OrgBudgetRefusalsRepo`・`OrgBudgetAdminRepo`・`OrgBudgetAdminLogRepo`・`OrgBudgetNoticesRepo`・`OrgBudgetSessionsRepo`・`OrgBudgetRetentionRepo` | 表ごとの SQL。コンストラクタは `DbQueryable`、メソッドは async。`@name` の SQL は `?` に直した |
| `PortOrgBudgetStore` (`port-org-budget-store.ts`、前の `SqliteOrgBudgetStore`) | 予約・精算・期限切れ・照合・依頼者の同定・鍵の版の登録 |
| `PortOrgBudgetAdmin` (`port-org-budget-admin.ts`、前の `SqliteOrgBudgetAdmin`) | 管理の API の口 (上限・人の行・停止スイッチ・鍵の版) |
| `PortOrgBudgetThresholdNotifier` (`port-org-budget-threshold-notifier.ts`) | しきい値の見回り |
| `ConsultRequesterBlocksRepo` | 止めた依頼者の印の照合・追加・やめる・旧い表からの移し替え・期限での消去 |
| `orgBudgetRetentionSteps` | 保存期間の掃除の段 (retention の `legacySqliteDatabase` を消した) |

- 予約・精算・期限切れ・夜の照合・依頼者の同定 (新しい依頼者の数の確かめと行の作成)・管理の書き込み・しきい値の印は、
  それぞれ口の書き込みのトランザクション 1 つで行う。SQLite では `BEGIN IMMEDIATE` で書き込みのロックを先に取るので、
  本体と worker (別のプロセス・接続) が並行しても「合計を読む → 判定 → 予約を書く」の間はほかの書き手が待つ (前と同じ)。
  2 つの接続からの交互の予約、2 つのプロセスからの同時の予約、同じ口に並べた予約のテストを口の上で回す。
- トランザクションの中では DB と同期の計算 (判定の純関数・HMAC) だけを行う。会社の一覧 (`SubsidiaryRepo`。§13.3 で口へ移した) と
  会社の名前は、トランザクションの前に読む。
- 起動前の判定の読み取り (`usageSnapshot`) と管理の画面の読み取りは、読み取りのトランザクションで同じスナップショットを読む。
- 同期の判定から呼ばれる所は無かった。呼ぶ側を await に直した: 相談 API の起動前の判定とターンの初め (止めた依頼者の照合、
  人と会社の同時セッションの数)、管理の API の同時セッションの数、止めた依頼者の管理の API。
- 組み立て (`createOrgBudgetRuntime`) は鍵の版の登録を待つので Promise を返す。止めた依頼者の印の repo は起動の流れで口の上に
  1 つ作り、API へ渡す (`consultBlocks`)。worker の Cc 自身のワンショットは、そのプロセスの口 (`currentDbPort`) の上に保存の口を作る。
- 方言: 口の上の SQL は C-7 で両方の DB で通る書き方に直した (§15.1)。
- Postgres での予約の排他は C-7 で入れた (§15.6)。方針は [組織キー予算](../feature/org-key-budget.md) §6.3 の「Postgres での排他」。

## 15. Postgres への載せ替え (移行の C-7)

C-7 は 4 本の PR に分ける: (1) 方言 (この節の 15.1)、 (2) Postgres の driver と台帳、 (3) スキーマ (baseline と別の保管庫)、
(4) 両方の DB で回すテスト。 既定は SQLite のまま。 Postgres へ切り替えるのは移行の C-12。

### 15.1 方言

口の上の SQL は、 できるだけ SQLite と Postgres の両方でそのまま通る書き方にする。 書き方が分かれる所だけ、 口の種類
(`db.kind`) から断片を作る (`src/db/port/dialect.ts` の `dialectOf`)。 SQLite の断片は前の SQL と同じ意味・同じ字句のまま。

| 前の書き方 (SQLite) | 両方で通る書き方 / 方言の断片 |
|---|---|
| `INSERT OR IGNORE` | `INSERT … ON CONFLICT DO NOTHING` (一意の衝突だけを飛ばす。NOT NULL などの誤りは前と違って飛ばさずに失敗する) |
| `INSERT OR REPLACE` | 消してから入れ直す (`auto_loop_activity`。並びの最後へ回る前の意味を保つ) か、 衝突の先を書いた `ON CONFLICT (…) DO UPDATE` |
| `ON CONFLICT DO UPDATE` (先の無いもの) | 先 (一意の列) を書く。 `SET` と `WHERE` の右の列は表の名前で修飾する (`count = t.count + excluded.count`。 Postgres は修飾しない列を曖昧として断る) |
| `x IS ?`・`x IS NOT ?` | `x IS NOT DISTINCT FROM ?`・`x IS DISTINCT FROM ?` |
| `? IS NULL` (引数だけの判定) | `CAST(? AS TEXT) IS NULL` (Postgres は型の分からない引数を断る) |
| 2 引数の `MAX(a, b)` | `dialect.greater(a, b)` (どちらかが NULL なら NULL。 Postgres の `GREATEST` は NULL を飛ばすので使わない) |
| 列を書かない `INSERT INTO t VALUES` | 列を並べて書く |
| `json_extract`・`json_type`・`json_valid` | `jsonText`・`jsonNumber`・`jsonBoolean`・`jsonIsString`・`jsonHas`・`jsonValid` |
| `json_set`・`json_remove` | `jsonSet` (値の型を書く。 Postgres の `jsonb_set` は途中の object を作らないので、 親がある道筋だけ)・`jsonRemove`・`jsonRemoveParams` |
| `IN (SELECT value FROM json_each(?))` | `IN (${jsonEachText()})`・`IN (${jsonEachInteger()})` |
| `json_group_array(json_object(…))` | `jsonGroupArrayObject` |
| `unixepoch()`・`instr`・`char` | `epochSeconds`・`position`・`charOf` |
| `date(?, '+9 hours')` | JS で日本時間の日付にしてから渡す (`jstDateOf`) |
| `GLOB 'cron:*'` | `substr(x, 1, 5) = 'cron:'` |
| `COLLATE NOCASE`・`COLLATE BINARY` (問い合わせの中) | 外す。 列の照合 (表の定義の `COLLATE NOCASE`) が比べ方を決める (Postgres の baseline は大小文字を区別しない照合を列に付ける) |
| camelCase の別名 (`AS caseId`) と camelCase の列 (`runId`) | 二重引用符で囲む (`AS "caseId"`。 Postgres は引用しない名前を小文字にする) |
| `SELECT` の別名を `WHERE` で使う | 副問い合わせにしてから絞る |
| `x IN ()` (値が 0 個) | Postgres の driver が `= ANY('{}')`・`<> ALL('{}')` に置き換える (SQLite と同じく、 左が NULL でも IN は偽・NOT IN は真) |
| `ORDER BY a = 'x' DESC` | `ORDER BY CASE WHEN a = 'x' THEN 1 ELSE 0 END DESC` (NULL の並ぶ位置を SQLite と揃える) |
| `rowid` | そのまま。 Postgres の baseline は、 `rowid` で並べる・返す表に `rowid bigint GENERATED BY DEFAULT AS IDENTITY` の列を足す |
| `LIKE` (大小文字を区別しない比べ方を頼る所) | `lower(x) LIKE lower(?)` (`management/runtime.ts` のリポジトリのパス)。 ほかの `LIKE` は、 JS で正確に確かめる前の絞り込みか、 大小文字の決まった値の前方一致 |

- JSON の列は Postgres でも text のまま持つ (前の SQLite と同じく、 JSON として読めない値も入りうる)。 読むときは必ず `IS JSON` で
  確かめてから jsonb に直す (`asJsonb`)。 Postgres は AND の左から順に評価するとは限らないので、 呼ぶ側の `json_valid` に頼らない。
  SQLite の `json_extract` は JSON でない値で失敗するので、 SQLite では前と同じく `jsonValid` を先に書く。
- `jsonText` は Postgres では文字の値を返す (数も文字)。 文字列と比べるとき・有無を見るときに使い、 数と比べるときは `jsonNumber` を使う。
- 断片に引数 (`?`) を入れてよいのは、 その断片が引数を 1 度だけ書くもの (`greater`・`jsonSet` の値・`jsonTextAtParam`) だけ。
  `asJsonb(expr)` は expr を 2 度書くので、 expr は列か、 引数を含まない式にする。
- `sessions.metadata` の委託の索引の式 (migration 155) は、 SQLite では字句まで同じ式を使い続ける (`delegationRunIdExpr`・
  `delegationCallNameExpr`)。 Postgres では同じ意味の式を作り、 baseline の索引も同じ関数から作る。
- 残した違い: NULL の並ぶ位置 (SQLite は昇順で先、 Postgres は昇順で後)。 NULL を含みうる列で並べる所は、 Postgres で回す
  テスト (§15.8。 回すのは C-8) で見つけたら直す。 `LIKE` の大小文字 (上の表)。 jsonb は鍵の順番を並べ替えて書き戻す
  (`jsonSet`・`jsonRemove` の後の文字列の鍵の順番が SQLite と違う。 読む側は JSON.parse するので意味は同じ)。


### 15.2 Postgres の driver と開き方

- 実装を選ぶのは env (`src/db/db-target.ts`)。 既定は SQLite (`CONCORDIA_DB_PATH`)。 `CONCORDIA_DB_BACKEND=postgres` で Postgres を使い、
  接続 URL は `CONCORDIA_DATABASE_URL` (Excubitor が Vault から Concordia のサービスにだけ渡す)。 URL が無ければ SQLite へ戻さずに止める。
  URL は最初に読んだときに `process.env` から外して預かる (Concordia が起動する子のプロセスへ渡さない)。 目標の値は JSON・inspect に URL を出さない。
- postgres.js (3.4.9) を読み込むのは `src/db/postgres/postgres-connection.ts` だけで、 そこへは動的な import でだけ届く
  (`openDbPort`・`openExistingConcordiaDbPort` が Postgres を選んだとき)。 SQLite で動く間は読み込まない (テストで確かめる)。
- 接続の束はプロセスの中で「URL・スキーマ・読み取り専用か」ごとに 1 つ。 名前付きの prepared statement は使わない。 NOTICE は捨てる。
  値の受け取り方は SQLite の口に揃える: bigint・numeric は数 (安全な整数を超えたら止める)、 真偽は 1/0、 json・jsonb は文字、
  timestamptz は `toISOString` の形。
- SQL は SQLite と同じ `?` で受け、 driver が `$n` に置き換える (文字列・引用符の名前・コメント・`$$` の中は数えない)。 値が 0 個の
  `IN ()` も driver が置き換える (§15.1)。
- 書き込みのトランザクションは `READ COMMITTED` で始め、 DB の中で 1 つの助言ロック (`concordia.state-write`) を取ってから進める。
  C-2〜C-5 で口へ移した「読んでから書く」処理は SQLite の `BEGIN IMMEDIATE` (書き手を 1 本にする) を前提にしているので、 Postgres でも
  書き手を 1 本ずつ通して同じ意味にする。 細かいロックで正しさを持つ所 (§15.6) は、 その上で自分のロックも取る。 読むトランザクションは
  `REPEATABLE READ READ ONLY` (1 つのスナップショット)。
- `openDb` (同期の版) は SQLite だけ。 Postgres を選んでいれば止める。 別のプロセスの道具 (知識の流れの worker) は
  `openExistingConcordiaDbPort` で、 env に従って SQLite か Postgres を開く (migration は当てない)。
- 本体の DB の外の SQLite (別の保管庫・ログの書庫) の置き場は、 Postgres を選んでも `CONCORDIA_DB_PATH` のディレクトリから決める。

### 15.3 Postgres の台帳とスキーマの指紋

- 本体の DB の Postgres の台帳は、 SQLite の台帳 (版 1〜181) と別に版 1 の baseline から数える
  (`src/db/postgres/concordia-migrations.ts`。 baseline は §15.7)。
- 台帳の表は bigint の列で先に作る (`schema_migrations`・`schema_meta`・`schema_fingerprints`。 SQLite の台帳の DDL は INTEGER で、
  Postgres では 32 bit になり ms の時刻が入らない)。
- 台帳にこのコードが知らない版があれば止める (`UnknownMigrationVersionError`。 新しいコードが当てた DB を古いコードで開かない)。
  当て方と checksum の確かめは SQLite と同じ `migrateOnPort`。
- スキーマの指紋: pg_catalog から口のスキーマの表・列・制約・索引・trigger・関数・sequence を読んで並べ、 SHA-256 にする
  (持ち主・権限・統計は含めない。 指紋の表そのものも含めない)。 最新の版の指紋が台帳に無ければ残し、 有れば比べて、 違えば止める
  (`SchemaFingerprintMismatchError`。 台帳の外で変えたスキーマの上では動かない)。 コードに期待する指紋 (`CONCORDIA_POSTGRES_FINGERPRINT`)
  は、 実機の Postgres で測るまで null。

### 15.4 DB のエラー

- Postgres の driver から出るエラーは、 すべて `redactDbError` (`src/db/port/db-error.ts`) で作り直す。 残すのは SQLSTATE・表名・制約名だけ
  (形を確かめ、 引用符や空白を含むものは落とす)。 DETAIL・HINT・WHERE・本文・走らせた SQL・bind した値は落とし、 元のエラーは cause にも
  残さない (cause をたどると値に届く)。 ログ・HTTP の応答へ行の値が出ないようにするため。

### 15.5 意思決定の記録 (blackbox) は SQLite に残す

- 意思決定の記録 (`@ludiars/blackbox`、 `lib/blackbox`。 元は Lapilli) は、 better-sqlite3 の接続を受け取って自分で表を作る (`blackbox_rules`・
  `blackbox_decisions`)。 このライブラリは Revisor のレビューに載っていないので、 C-7 では口の上へ移さず、 Postgres の版も作らない。
- そのため Postgres で動くときも、 意思決定の記録は手元の SQLite に置く: `CONCORDIA_DB_PATH` と同じディレクトリの
  `concordia-blackbox.sqlite` (`localSqlite()`、 `src/db/index.ts`)。 SQLite で動くときは前と同じく本体の DB の接続を使う。
  ハーネスの判定・委託の手間の見積もり・タスクの完了の判定がこの接続を使う。 本体の DB の表と結ぶ SQL は無い。
- 夜の VACUUM と WAL の見張りは、 この手元の SQLite に当てる (Postgres の掃除は Postgres の側の運用)。
- `lib/blackbox` を Revisor に載せたら、 口の上へ移して Postgres の表にするかを決め直す (C-8 以降)。

### 15.6 細かいロック

- 組織キー予算 ([org-key-budget.md](../feature/org-key-budget.md) §6.3): 予約・精算・期限切れ・依頼者の同定・人の行をまとめる/分ける・
  夜の照合は、 書き込みのトランザクションの頭で関わる段の鍵を文字列の昇順にまとめてロックする (`lockKeysInOrder`・
  `src/org-budget/port-budget-locks.ts`)。 Postgres は `pg_advisory_xact_lock(hashtextextended('concordia:org-budget:tier:<段>', 0))`、
  SQLite は何もしない。 段が行を読まないと分からない操作 (精算・期限切れ・まとめる/分ける・照合) は、 読む → ロック → 読み直す。
  照合は全体の鍵 (`org-budget:reconcile`) も一緒に取り、 読み直しで増えた (ロックしていない) 段の升目は次の回に回す。
- 委託の待ち行列: 払い出す run を選ぶ 2 つの `SELECT` に `FOR UPDATE SKIP LOCKED` を付ける (`dialect.forUpdateSkipLocked()`。
  SQLite は何も足さない)。 その後の `UPDATE … WHERE status = …` の条件と fencing の番号は前のまま。
- 今は §15.2 の書き手の直列化があるので、 これらのロックは直列化を外したとき (C-8 以降で並行を許すとき) にも正しさを保つための備え。
  両方とも Postgres の上の並行のテストを書いた (§15.8。 `advisory-locks.pg.test.ts`・`queue-claim.pg.test.ts`)。

### 15.7 スキーマ (Postgres の baseline と別の保管庫)

- 初回の利用で作っていた表 (`lazySchema` と、 repo の開き方・初期化の関数の `CREATE TABLE IF NOT EXISTS`) を SQLite の
  migration 181 (`first-use-tables`) に移した。 41 の表と 12 の索引: 自動ループ・雑務・日次ゴール・道具の試験の依頼・知識の流れ・
  知識の検索・会議のリンク・スプリントの対話・Actio の振り分け。 既に作られた表はそのまま残し、 後から足した列が無ければ足す。
  - repo の側の DDL は、 Postgres の口では何もしない (`createsFirstUseTables`)。 SQLite では、 migration を当てていない DB で
    repo を使うテストのために残す。 migration を当てた DB で repo の DDL が何も変えないことをテストで確かめる
    (`first-use-tables-migration.test.ts`。 repo の DDL だけに表・列を足すと落ちる)。
- Postgres の baseline は手で書かず、 SQLite の migration を全部当てた DB から作る (`src/db/postgres/baseline-generator.ts`)。
  本体の DB と 4 つの別の保管庫の baseline を `src/db/postgres/baselines/*.ts` に凍結し、 Postgres の台帳の版 1 にする
  (`concordia-migrations.ts`・`side-store-migrations.ts`)。 道具は `node --import tsx tools/generate-postgres-baselines.mjs`。
  テスト (`baselines.test.ts`) が、 今の SQLite のスキーマから作った文と凍結した文を比べる。
  - SQLite の台帳に版を足すと、 このテストが落ちる。 baseline をまだどこにも当てていなければ道具で作り直し、 当てた後は
    Postgres の台帳に同じ変更の版を足す (baseline は書き直さない)。
- 作り方の決まり:

| SQLite | Postgres |
|---|---|
| `INTEGER`・`TEXT`・`REAL` | `bigint`・`text`・`double precision` |
| 1 列の `INTEGER PRIMARY KEY` (rowid の別名。 `AUTOINCREMENT` を含む) | `bigint GENERATED BY DEFAULT AS IDENTITY` (値を渡せばその値。 C-10 で写した後は sequence を合わせる) |
| `COLLATE NOCASE` の列 | 照合 `nocase` (ICU の `und-u-ks-level2`、 非決定的)。 Postgres 18 より前は非決定的な照合の列に `LIKE` を使えないので、 その列には `LIKE` を書かない (今は無い) |
| `rowid` を SQL に書く表 (`CONCORDIA_ROWID_TABLES`) | `rowid` の列を足す。 rowid の別名の主キーがある表はその列と同じ値の生成列、 無い表は IDENTITY と一意の索引。 `SELECT *` の結果に `rowid` が増える |
| CHECK の `typeof(x) = 'integer'` | 外す (列が `bigint`) |
| 既定値 `CURRENT_TIMESTAMP` (text の列) | `to_char(timezone('UTC', now()), 'YYYY-MM-DD HH24:MI:SS')` (SQLite と同じ形) |
| 外部キー | 全部の表を作った後に `ALTER TABLE … ADD CONSTRAINT` (SQLite は `foreign_keys = ON` で動いている) |
| 式の索引 (migration 155 の委託の索引) | `delegationRunIdExpr("postgres")`・`delegationCallNameExpr("postgres")` で作った式 (照会と同じ式) |
| migration が入れた行 (`autonomous_loop_breaker`・`playtest_delivery_evidence` の 1 行) | INSERT と、 IDENTITY の続きの `setval` |
| 台帳の表 (`schema_migrations`・`schema_meta`) | 含めない (Postgres の台帳が bigint の列で作る) |

- 読めない形 (知らない型・関数を使う既定値・SQLite の関数を使う CHECK・対応の無い式の索引) は写さずに止める。
- 別の保管庫は、 env で Postgres を選べば保管庫ごとのスキーマ (`cc_cloud_observation`・`cc_cloud_aws`・`cc_cloud_colab`・
  `cc_glab_unity_hub`) に置く (`openSideDb`)。 書ける口で開くときはスキーマが無ければ作り、 その台帳を当てる。 `onlyIfExists` は
  スキーマが無ければ null、 読み取り専用の口はスキーマが無ければ止める。
- GLab-UnityHub の時刻の列は `timestamptz` にした (§12.2)。 書く値は ISO 8601 の文字のまま渡し (Postgres が時刻に直す)、
  読む値は driver が `toISOString` の形に戻す。 比べ方は時刻の比較になる。
- Postgres のスキーマの指紋の期待値 (`CONCORDIA_POSTGRES_FINGERPRINT`) は、 実機の Postgres で baseline を当てて測るまで null。

### 15.8 両方の DB で回すテスト

- 同じ確かめを SQLite と Postgres の口の両方で回す。 確かめは `tests/helpers/port-contract.ts` に 1 回だけ書き、 SQLite は
  `src/db/port/port-contract.test.ts` (いつもの実行)、 Postgres は `src/db/port/port-contract.pg.test.ts` から呼ぶ。
- Postgres で回すテストは名前を `*.pg.test.ts` にする。 いつもの実行 (`vitest.config.ts`) は読まず、 `npm run test:postgres`
  (`vitest.postgres.config.ts`) だけが読む。
  - 使い捨ての DB は `@ludiars/test-db` (Excubitor の `packages/test-db` を `lib/test-db` に写したもの) が作って消す。
    本体の DB の baseline を当てた雛形を 1 回作り、 ファイルごとに複製する (`tests/helpers/postgres.ts`)。
  - `TEST_DATABASE_URL` が無ければ各ファイルの `beforeAll` で落ちる (`MissingTestEnvError`)。 飛ばさない。 Postgres のテストが
    回っていないことを「通った」と見せないため。
- 今ある Postgres のテスト:

| ファイル | 確かめること |
|---|---|
| `src/db/port/port-contract.pg.test.ts` | 口の契約 (SQLite と同じ)。 読み取りのトランザクションで書けない。 driver のエラーに bind した値・DETAIL・HINT が残らない。 空の `IN ()` |
| `src/db/postgres/baselines.pg.test.ts` | 本体の DB と 4 つの別の保管庫の baseline が当たる。 開き直しで何も当てない。 IDENTITY の続きが入れた行の後。 指紋を出す (測ったら `CONCORDIA_POSTGRES_FINGERPRINT` に置く) |
| `src/db/port/advisory-locks.pg.test.ts` | 組織キーの予算の助言ロック (§15.6): 同じ鍵は待つ、 違う鍵は待たない、 逆の順番で頼んでも行き詰まらない |
| `src/delegation/queue-claim.pg.test.ts` | 委託の払い出しの `FOR UPDATE SKIP LOCKED`: 押さえられた行を待たずに次の行を取る、 同時の払い出しが同じ run を取らない |

- Augur: Postgres のテストは `.augur/tests.jsonl` に `runner: "command"` (`vitest.postgres.config.ts` でそのファイルを回す)、
  `status: "candidate"`、 `tags: ["db"]` で載せる。 `candidate` は PR・domain・all の束に入らないので、 Revisor のレビュー
  (既定の `local` の bus、 `TEST_DATABASE_URL` を渡さない) では回らず、 レビューを落とさない。
  回すときは `db` の bus (`.augur/tests.config.json`。 `env` に `TEST_DATABASE_URL` だけを通す) で `ids:` の束を指定する。
  - pg-test (テスト専用の Postgres) ができたら、 `db` の bus で回して通ることを確かめてから `active` にし、 Revisor が
    `db` の bus でも束を回すようにする (Revisor の R-4 が DB の要るテストにだけ `TEST_DATABASE_URL` を渡す配線。 Excubitor の spec/feature/test-clusters.md)。 それまでは Postgres のテストを回す役は C-8 の作業。

### 15.9 C-8〜C-10 への引き継ぎ

- C-8 (Postgres で動かす):
  - pg-test で `npm run test:postgres` を回し、 落ちたものを直す。 測った指紋を `CONCORDIA_POSTGRES_FINGERPRINT` に置く。
    Augur の Postgres のテストを `active` にし、 Revisor のレビューに `db` の bus を足す。
  - §15.1 の残りの違い (NULL の並び順・`LIKE` の大小文字・jsonb の鍵の順番・`SELECT *` に増える `rowid`) をテストで探して直す。
  - 書き手の直列化 (§15.2) を外すかを決める。 外すなら §15.6 のロックで足りるかを並行のテストで確かめる。
  - Postgres の後始末 (VACUUM・統計) と、 夜の VACUUM・WAL の見張りを Postgres のときどうするか (今は blackbox の SQLite だけを見る)。
- C-9 (資格情報と配り先): **済 (2026-12-10)。** §17.2 の表のとおり、 本体・worker・別の保管庫を開くプロセス・観測の受け取り
  (`concordia-cloud-artifact`) に要るものだけを配る。 読むだけのプロセスには読み取り専用の資格情報
  (`CONCORDIA_DATABASE_READONLY_URL`) だけを渡す口を作った (今は読むだけのプロセスは無い)。
- C-10 (データを写す): SQLite の本体の DB と 4 つの別の保管庫を Postgres へ写す道具。 写した後に IDENTITY の sequence を
  `setval` で合わせる。 GLab-UnityHub の時刻の列は文字から `timestamptz` に直す。 意思決定の記録 (§15.5) は写さない
  (SQLite に残す)。 → §16 で入れた。

## 16. データの写し (移行の C-10)

- 道具は `tools/db-copy.mjs` (本体は `src/db/copy/`)。 決まりは [db-copy](../feature/db-copy.md)。 運用者が手で走らせ、
  サービスのコードからは呼ばない。 写す先は pg-local の作業用の DB だけ (pg-test のロールの URL と、 サービスの
  `CONCORDIA_DATABASE_URL` と同じ DB は断る)。
- 本体の DB と 4 つの別の保管庫 (§12。 観測は `concordia-cloud-artifact` の置き場のファイル) を、 同じ DB の既定のスキーマと
  保管庫ごとのスキーマへ写す。 表と列は台帳を全部当てた SQLite から作る (baseline と同じ元。 §15.7)。
- 写した後に IDENTITY の sequence を `setval` で合わせる (AUTOINCREMENT の表は `sqlite_sequence` の使った番号も含める)。
  `rowid` を SQL に書く表で rowid の別名が無い表は、 SQLite の rowid を Postgres の `rowid` の列へそのまま写す。
- GLab-UnityHub の時刻は、 正規形 (`toISOString`) でない行が 1 つでもあれば `non_canonical_time` で報告して写さない。
- 比べ方は正規化したハッシュ (JSON の鍵を並べ替える・並べ方を DB に頼らない) なので、 §15.1 の残した違い (NULL の並び・
  `LIKE` の大小文字・jsonb の鍵の順番) で写しの確かめが食い違わない。
- SQLite だけの印 (台帳・`schema_meta` の `version` と `retention.last_success_at`・`sqlite_sequence`・意思決定の記録) の扱いは
  db-copy.md の SPEC-DB-COPY-TABLES。
- C-11 への引き継ぎ: 毎晩の比較は `verifyStore` (`src/db/copy/copy-engine.ts`) の正規化したハッシュを使える。 切り替え後に
  SQLite へ戻すときは `reverse` で新しいファイルを作る。 本体の DB の SQLite にある意思決定の記録 (§15.5) は、 Postgres へ
  切り替えると手元の `concordia-blackbox.sqlite` に移るが、 今の記録を移す道具はまだ無い (C-11/C-12 で決める)。

## 17. KVS と資格情報の配り先 (移行の C-9)

### 17.1 KVS

KVS (Excubitor の `garnet-app`) は速さと通知だけに使う。決まりと種類は [KVS の信号](../feature/kvs-signals.md)。

- 正しさに関わるもの (待ち行列・記録・worker の lease・予算の予約・委託の払い出し) は DB に残す。§15.6 のロックも DB のまま。
- KVS に置くのは、イベントの中継 (許可した種類と項目だけ)・セッションの presence・速さのための排他・Codex の枠の写し・
  相談の上限に達した依頼者の印だけ。本文と生の ID は置かず、キーにはすべて TTL を付ける。
- 既定は使わない (`CONCORDIA_KVS` 無し)。使うのは切り替え (移行の段階 F) で `CONCORDIA_KVS=on` を置いてから。
  落ちているときは今までの動き (DB だけ) に戻る。

### 17.2 資格情報の配り先

正本は `src/db/credential-distribution.ts` の表。Excubitor は Vault の値をサービスごとの紐付けで env に渡す。各プロセスは入口
(子を起こす前) で `adoptProcessCredentials(process.env)` を呼び、資格情報を env から外して預かる (`src/db/process-credentials.ts`)。
子のプロセス (AI のセッション・道具・git) へは渡らない。

| code | Postgres | KVS (`CONCORDIA_KVS`・`CONCORDIA_KVS_URL`) | `CONCORDIA_KVS_HMAC_KEY` |
|---|---|---|---|
| `concordia` (本体) | `CONCORDIA_DATABASE_URL` (本体の DB と 4 つの別の保管庫のスキーマ) | 渡す | 渡す |
| `concordia-control` | `CONCORDIA_DATABASE_URL` | 渡さない | 渡さない |
| `concordia-cost` | `CONCORDIA_DATABASE_URL` | 渡す | 渡さない |
| `concordia-workflow` (別に起こすとき) | `CONCORDIA_DATABASE_URL` | 渡す | 渡さない |
| `concordia-chat` (別に起こすとき) | `CONCORDIA_DATABASE_URL` | 渡す | 渡さない |
| `concordia-glab-unity-hub` | `CONCORDIA_DATABASE_URL` | 渡さない | 渡さない |
| `concordia-knowledge` | `CONCORDIA_DATABASE_URL` | 渡さない | 渡さない |
| `concordia-cloud-artifact` | `CONCORDIA_DATABASE_URL` (観測の保管庫のスキーマ `cc_cloud_observation` だけのロール) | 渡さない | 渡さない |
| `concordia-widget-bridge` | 渡さない (DB を開かない。届いても入口で捨てる) | 渡さない | 渡さない |

- どのサービスにも `CONCORDIA_DB_BACKEND` (秘密ではない) を切り替え (C-12) で置く。
- 読むだけのプロセスには `CONCORDIA_DATABASE_READONLY_URL` (読み取り専用のロール) だけを渡す。`PostgresTarget` は読み取り専用の口
  (`readOnly`) をその URL で開き、書ける口を開こうとしたら止める。書くプロセスに読み取り専用の URL も渡せば、読み取り専用の口は
  そのロールで開く。今は読むだけのプロセスは無い (どのサービスも書く)。C-10・C-11 で写しの検証・毎晩の比較の道具を足すときは、
  表に `database: "read"` の行を足す。
- 表に無いサービスへは配らない。表に無い資格情報が届いても、入口で env から外して使わない。
- テストが、catalog の Concordia のサービスと §12.2 の別の保管庫を開くプロセスを表が漏れなく含むことを確かめる。

### 17.3 C-11 への引き継ぎ

- 毎晩の比較の道具は読むだけなので、§17.2 の表に `database: "read"` の行を足し、`CONCORDIA_DATABASE_READONLY_URL` だけを渡す。
  入口で `adoptProcessCredentials(process.env)` を呼び、`openExistingConcordiaDbPort(path, { readOnly: true })` で開く。
- 本物の KVS でのテスト (`npm run test:kvs`) を garnet-test で回し、Augur の candidate を active にする。Revisor のレビューに
  `kvs` の bus を足す。
- 切り替え (段階 F) で `CONCORDIA_KVS=on` を置く前に、共有の `garnet` に本文を置く HTTP の応答のキャッシュ
  (`src/shared/redis-cache.ts`) をどうするか決める (KVS の信号の §12)。
