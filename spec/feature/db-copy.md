---
type: feature
title: "db-copy — Concordia の DB を SQLite と Postgres の間で写す道具"
description: "運用者が手で走らせる写しの道具 (移行の C-10)。本体の DB と 4 つの別の保管庫の SQLite を pg-local の作業用の DB へ写し、件数と正規化したハッシュで確かめ、型・NUL・時刻の形の問題を写す前に報告する。試し実行と、Postgres から新しい SQLite へ戻す逆向きを持つ。IDENTITY の sequence を合わせ、GLab-UnityHub の時刻を timestamptz に直す。報告は表名・主キー・ハッシュ・code だけ。"
service: concordia
domain: persistence
tags:
  - database
  - migration
  - postgres
status: draft
related:
  - spec/design/db-port.md
---
# Concordia の DB の写しの道具

DB の移行計画の C-10 にあたる。Concordia の SQLite の DB (本体と 4 つの別の保管庫) を Postgres へ写し、写せたことを
確かめる道具と、Postgres から SQLite へ戻す道具。Revisor の写しの道具 (Revisor の `spec/feature/state-db-copy.md`、R-7) と
同じ形・同じ守りにしてある。二重書き・毎晩の比較・読み替え・戻しの手順 (C-11) は下の「C-11: 移行の運用」で扱い、切り替えは C-12。
毎晩の比較は、この道具の突き合わせ (`verifyStore`・正規化したハッシュ) を使える。

道具は `tools/db-copy.mjs` (本体は `src/db/copy/`)。Concordia のサービスもコードもこれを呼ばない (テストが、`src/` の
ほかのファイルが `src/db/copy/` を読み込んでいないことを確かめる)。

## SPEC-DB-COPY-COMMANDS: 使い方

```
node --import tsx tools/db-copy.mjs stores [--json]
node --import tsx tools/db-copy.mjs scan    --store <name> --db <file> [--json]
node --import tsx tools/db-copy.mjs copy    --store <name> --db <file> --target-database <db> --dry-run [--json]
node --import tsx tools/db-copy.mjs copy    --store <name> --db <file> --target-database <db> --service-stopped [--json]
node --import tsx tools/db-copy.mjs verify  --store <name> --db <file> --target-database <db> [--json]
node --import tsx tools/db-copy.mjs reverse --store <name> --out <new file> --source-database <db> --dry-run [--json]
node --import tsx tools/db-copy.mjs reverse --store <name> --out <new file> --source-database <db> --service-stopped [--json]
```

| 命令 | すること | 書くもの |
|---|---|---|
| `stores` | 写す保管庫の一覧 (名前・ファイル名・置き場の決まり・Postgres のスキーマ・書くプロセス) | 無し |
| `scan` | SQLite を読み取り専用で開き、表ごとの件数・ハッシュ、採番、形・台帳・型と NUL の問題を数える | 無し |
| `copy` | SQLite → 空の Postgres の作業用の DB へ写し、写した先を読み直して突き合わせる | Postgres (`--dry-run` は rollback) |
| `verify` | SQLite と Postgres の件数・主キーごとのハッシュ・採番を突き合わせる | 無し |
| `reverse` | Postgres → 新しい SQLite のファイルへ写し、突き合わせる | 新しいファイル (`--dry-run` と失敗は消す) |

保管庫 (`--store`) は 5 つ。全部を同じ作業用の DB へ写す (サービスと同じ置き方。spec/design/db-port.md §12.2)。

| 保管庫 | ファイル | 置き場 | Postgres のスキーマ |
|---|---|---|---|
| `concordia` | 本体の DB | env `CONCORDIA_DB_PATH` | 既定のスキーマ |
| `cloud_observation` | `observations.sqlite` | env `CONCORDIA_ARTIFACT_ROOT` の直下 (Cc の作業ディレクトリの外。書くのは別サービス `concordia-cloud-artifact`) | `cc_cloud_observation` |
| `cloud_aws` | `runs.sqlite` | 本体の DB のディレクトリの `cloud-work/aws` | `cc_cloud_aws` |
| `cloud_colab` | `colab-runs.sqlite` | 本体の DB のディレクトリの `cloud-work/colab` | `cc_cloud_colab` |
| `glab_unity_hub` | `glab-unity-hub.sqlite` | env `GLAB_UNITY_HUB_DB_PATH`、無ければ本体の DB のディレクトリ | `cc_glab_unity_hub` |

- 置き場 (`--db` / `--out`) と接続先の DB の名前 (`--target-database` / `--source-database`) は必須。既定の置き場を
  黙って開かない。`--db` は SQLite のファイルでなければ断る。SQLite は env (`CONCORDIA_DB_BACKEND`) に依らず SQLite として開く。
- 接続 URL はコマンドラインに置かず、env `CONCORDIA_COPY_DATABASE_URL` から読む。URL の DB の名前が引数の名前と
  違えば断る (どこへ書くかを運用者が 2 か所で言う)。
- 次の URL は断る: pg-test のテスト用のロール (`ludiars_test`) の URL (本番のデータを pg-test に入れない。移行の設計
  §5.4 C・D11)、サービスの `CONCORDIA_DATABASE_URL` と同じ DB (ホスト・ポート・DB の名前が同じ。ロールは問わない) を指す URL。
- 書く命令 (`copy` / `reverse`) は `--service-stopped` (サービスを止めた宣言) か `--dry-run` が要る。道具はサービスが
  止まっているかを自分では確かめられない (Revisor のワーカーの印に当たるものが無い)。代わりに、写す元を 2 回読み、
  1 回目のスナップショットと同じ行かをハッシュで確かめる (違えば `source_changed` で写さない)。
- 誤りの文と報告に URL を出さない。Postgres の誤りは口の `redactDbError` を通る (SQLSTATE・表名・制約名だけ)。
- 終了コード: 問題・ずれが無ければ 0、あれば 1。

## SPEC-DB-COPY-FLOW: 写し方

1. 写す元を 1 つのスナップショット (読むトランザクション) で読み、行ごとのハッシュと値の検査を取る。SQLite の写す元は、
   表と列の形・台帳の版・外部キーの破れも確かめる。問題が 1 件でもあれば、写す先に何も書かずに `refused_source_issues` で止める。
2. 写す先 (Postgres) の 1 つの書き込みトランザクションで:
   - 表と列が計画と同じか確かめる (違えば `target_shape`)。
   - 写す先が migration の作ったままの状態か確かめる。空の表は空、migration が行を入れる表
     (`autonomous_loop_breaker`・`playtest_delivery_evidence`) はその行だけ (違えば `target_not_empty`。上書きしない)。
     その行は消してから写す元の行を入れる。
   - 写す元を頁ごとに読み直しながら、外部キーの親の表から順に入れる。1 と同じ行かをハッシュで確かめる (違えば `source_changed`)。
   - 採番を合わせる (下の「採番」)。
   - 写した先を読み直し、件数・主キーごとのハッシュ・採番を突き合わせる。ずれがあれば `verification_failed` で rollback。
   - `--dry-run` は全部が通っても rollback する (`dry_run_rolled_back`)。
3. Postgres の `setval` は rollback で戻らないので、写さなかったとき (試し実行・失敗) は、始める前に読んだ sequence の状態へ戻す。
   試し実行の後に残るのは、Postgres の台帳の migration (スキーマ・baseline が入れる行) だけ。
4. 写す元は、写す先のトランザクションの外で頁ごとに読む。SQLite の口のトランザクションは DB 以外を待てない
   (spec/design/db-port.md §3) ので、2 つの DB のトランザクションを重ねない。2 回目の読みはハッシュで 1 回目と比べる。
5. `reverse` は、写す先の SQLite をアプリと同じ台帳 (本体は `applyMigrationsOnPort`、別の保管庫は各保管庫の migration) で
   作ってから写す。表・索引・台帳と migration が入れた行はアプリの台帳が書く。SQLite のトランザクションは Postgres の
   読み取りを待てないので、頁ごとの短いトランザクションで入れ、試し実行と写せなかったときは作ったファイル (`-wal`・`-shm`・
   `-journal` も) を消す。既に在るファイルには書かない。

トランザクションの上限は、サービスを止めて走らせる道具なので長くする (6 時間・操作の間 10 分。`COPY_TRANSACTION_LIMITS`)。
サービスの口の上限は変えない。

## SPEC-DB-COPY-TABLES: 写す表と列、SQLite だけの印の扱い

写す表と列は手で並べない。保管庫の SQLite の台帳を全部当てた in-memory の DB から作る (`src/db/copy/copy-plan.ts`)。
Postgres の baseline と同じ元・同じ設定 (`baselineOptionsFor`。rowid の列を足す表・列の型の上書き) なので、表と列は
baseline と一致する (テストが凍結した baseline の文と突き合わせる)。

- 列の型: `INTEGER` → bigint、`TEXT` → text、`REAL` → double precision、`BLOB` → bytea、GLab-UnityHub の時刻の列 → timestamptz。
- 写す元の SQLite の表と列が計画と違えば写さない (`missing_table`・`missing_column`・`unexpected_column`、計画に無い表は
  `unexpected_table`)。写す先の Postgres は information_schema で同じことを確かめる (`target_shape`)。
- 表の並び: 外部キーの親を先に入れる。自分の表を指す外部キー (`major_inject_history.parent_version_id`) は、指す先の行が
  主キーの順で後ろにあると入れられないので、写す前に `self_reference_order` で報告する。写す元の外部キーの破れは
  `PRAGMA foreign_key_check` で `foreign_key_violation` (表と rowid だけ) として報告する。
- `observation_previews.bytes` (BLOB) は Buffer のまま bytea へ写す。ハッシュもバイト列。

SQLite だけの印と、写さないもの:

| もの | SQLite → Postgres | Postgres → SQLite |
|---|---|---|
| 台帳 (`schema_migrations`) | 写さない。写す元が、このコードの SQLite の台帳と同じ版・同じ checksum まで当たっていることを求める (`sqlite_migration_pending`・`unknown_migration`・`migration_checksum_mismatch`)。Postgres は自分の台帳 (版 1 の baseline) を当てる | 写す先を作るときにアプリの台帳が書く |
| `schema_meta` の `version` | 写さない (台帳の版。Postgres の台帳が自分で書く) | 同じ |
| `schema_meta` の `retention.last_success_at` | 写さない。掃除を当てた DB の印で、写した先ではサーバが最初の掃除の後に自分で書く (それまでは掃除をすぐ走らせる。`shouldRunRetentionSweep`) | 写さない |
| `schema_meta` のほかの鍵 (設定。秘密は secret-box で暗号化したまま) | 行として写す | 行として写す |
| `sqlite_sequence` (AUTOINCREMENT の使った番号) | 行としては写さず、sequence に直す (下の「採番」) | AUTOINCREMENT の表だけ、sequence の次の番号 − 1 を書く |
| SQLite の rowid | `rowid` を SQL に書く表 (`CONCORDIA_ROWID_TABLES`) のうち rowid の別名の主キーが無い表は、Postgres の `rowid` (IDENTITY) へ同じ値を写す (並びを保つ)。別名がある表の `rowid` は Postgres の生成列なので写さない。ほかの表の rowid は写さない | 同じ値を `rowid` に入れる |
| 意思決定の記録 (`blackbox_rules`・`blackbox_decisions`) | 写さない (spec/design/db-port.md §15.5。Postgres で動くときも手元の SQLite)。写す元にあっても `unexpected_table` にしない | 写す先に作らない |
| `sqlite_stat1` などの `sqlite_*` | 写さない | 写さない |

## SPEC-DB-COPY-COUNTERS: 採番 (IDENTITY の sequence)

採番のある表は、1 列の INTEGER の主キー (rowid の別名) の表と、上の `rowid` を写す表。

- SQLite の「次の番号」: 列の最大 + 1。AUTOINCREMENT の表は `sqlite_sequence` の値と列の最大の大きい方 + 1 (消した番号を
  使い回さない)。
- Postgres の「次の番号」: sequence の状態 (`is_called` なら `last_value + 1`、でなければ `last_value`)。
- SQLite → Postgres: `setval(<sequence>, 次の番号, false)` (次の `nextval` がその番号)。突き合わせは一致を求める。
- Postgres → SQLite: AUTOINCREMENT の表は `sqlite_sequence` に次の番号 − 1 を書き、一致を求める。ほかの表は SQLite が
  最大 + 1 から振るので一致を求めない (`strict: false`)。
- 写す元の採番が、使われた番号の最大以下なら `counter_behind` で写さない。

## SPEC-DB-COPY-CHECKS: 型と NUL と時刻の形の報告

写す前に 1 行・1 列ずつ確かめる (`src/db/copy/row-checks.ts`)。SQLite の値の事実は DB の側で取る (`typeof()`、
`CAST(… AS BLOB)` のバイト列、安全な整数を超える整数。読んだ値だけでは見分けられないため)。

| code | 意味 |
|---|---|
| `not_null` | NOT NULL の列 (主キーを含む) が NULL |
| `type_mismatch` | 列の型と違う値 (INTEGER の列の文字・小数、TEXT の列の BLOB など) |
| `nul_character` | text の列に NUL がある (Postgres の text に入らない) |
| `invalid_utf8` | 保存されたバイト列が正しい UTF-8 でない (読むと置き換わり、写すと値が変わる) |
| `invalid_unicode` | 対になっていないサロゲートを含む |
| `out_of_range` | 整数が JavaScript の安全な整数に収まらない (口の driver が読めない) |
| `non_canonical_time` | GLab-UnityHub の時刻の列が `toISOString` の正規形 (24 文字・UTC) でない。正規形でない文字は timestamptz に直すと比べ方が崩れうるので写さない (spec/design/db-port.md §12.2) |
| `self_reference_order`・`foreign_key_violation` | 上の「表の並び」 |
| `unread_rows`・`counter_behind` | 読めなかった行がある・採番が遅れている |

方針: 1 件でもあれば写さない。直し方 (その行を消す・直す) は運用者が決める。

## SPEC-DB-COPY-DIGEST: 件数と正規化したハッシュ

- 行のハッシュ: 列の型から決めた形に正規化して並べた SHA-256 (`src/db/copy/row-digest.ts`)。driver の違い (BLOB の
  Uint8Array と bytea の Buffer) を吸収し、NULL と空文字、整数と小数を区別する。
- JSON の object・配列として読める text は、鍵を並べ替えた形にしてからハッシュを取る。Postgres の jsonb は書き戻すときに
  鍵の順番を変える (spec/design/db-port.md §15.1 の残した違い) ので、写した後の書き込みで鍵の順番が変わっても同じ行とみなす。
- 表のハッシュ: 主キーのバイト順に「主キー + 行のハッシュ」を並べた SHA-256。並べ方を DB に頼らないので、NULL の並ぶ位置
  (SQLite は昇順で先、Postgres は後) と照合の違いで食い違わない。比べ方に `LIKE` は使わない。
- timestamptz は driver が `toISOString` の形で返すので、正規形の文字の SQLite と同じハッシュになる。
- 突き合わせのずれは、表・主キー・code (`missing_in_target` / `unexpected_in_target` / `digest_differs`)・両側の行のハッシュで返す。

## SPEC-DB-COPY-REPORT: 報告の形 (移行の設計 §4.6)

報告に出すのは表名・列名・主キー・ハッシュ・件数・採番の値・問題の code だけ。行の値・差分の中身・SQL のパラメータ・
接続 URL は出さない。問題とずれの一覧は 100 件までで、件数は全部数える (`total`・`byCode`・`truncated`)。報告を
保存するなら、同じく本文を持たない形で 30 日で消す (道具は保存しない)。

## 運用者の手順 (初回の写し。移行の設計 §5.4 C)

1. Concordia の本体・worker と、別の保管庫を書くサービス (`concordia-cloud-artifact`・`concordia-glab-unity-hub`) を止める。
   5 つのファイルと、その `-wal`・`-shm` を写す (バックアップ)。
2. 写す元の台帳を今のコードと揃える: 今の Concordia で一度起動して migration を当ててから止める (台帳が古いと
   `sqlite_migration_pending`)。
3. `node --import tsx tools/db-copy.mjs stores` で保管庫と置き場の決まりを見る。保管庫ごとに `scan --store <name> --db <file>`
   で問題が 0 件かを見る。
4. pg-local に作業用の DB を作る (`LOCALE_PROVIDER builtin`・`C.UTF-8`。**pg-test には作らない**)。その URL を
   `CONCORDIA_COPY_DATABASE_URL` に置く (コマンドラインに置かない)。
5. 保管庫ごとに `copy --store <name> --db <file> --target-database <db> --dry-run` で試す。
6. 保管庫ごとに `copy … --service-stopped` で写す。
7. 保管庫ごとに `verify --store <name> --db <file> --target-database <db>` で確かめる。
8. 試し実行だけで終えるときは、作業用の DB を消す。サービスは SQLite のまま起動する (切り替えは C-12)。

戻すとき (`reverse`) は、サービスを止めた状態で保管庫ごとに新しいファイルへ写してから、そのファイルを元の置き場へ人が
置き換える (道具は既存のファイルを上書きしない)。意思決定の記録は Postgres に無いので、戻すときは手元の
`concordia-blackbox.sqlite` の扱いを別に決める (C-11 の戻しの手順)。

## C-11: 移行の運用 (二重書き・毎晩の比較・読み替え・戻し)

判断と実行計画は native 側の `native/src/db_migration/migration_ops` が持つ (TS 新規実装を避ける。項目10)。
実データの写し・突き合わせはこの道具 (`tools/db-copy.mjs`) が行い、運用側は計画 (`plan_for` / `nightly_verify_plan`)
の argv を順に走らせる。接続 URL は計画に入れず、道具が env から読む。

- 段階: `idle` → `dual_write` (二重書き。読みは SQLite) → `verifying` (毎晩の比較で実績を貯める) →
  `read_switched` (読み替え済み。二重書きは戻しのため継続)。戻し (`rolling_back`) は進んでいる段階なら
  いつでも始められるが、サービス停止の宣言が要る。`reverse` の突き合わせが通って初めて `idle` に戻る。
- 読み替えの条件: 毎晩の比較が 3 回続けて通ること (`kVerifyPassesToSwitch`)。1 回の成功では切り替えない。
  読み替え後に比較が落ちても自動では戻さない (戻しは人の判断)。
- 毎晩の比較: 既定 03:00 JST (`next_nightly_ms`)。書かない `verify` だけなのでサービスを止めなくてよい。
  同じ晩に 2 回走らせず (`nightly_due`・鍵は JST 日付の `nightly_key`)、止まっていた間の取りこぼしは
  起動後に 1 回にまとめる。スケジューラ (Excubitor / cron) はこの判定と鍵を使って重複実行を防ぐ。
- 書く手 (`copy` / `reverse`) は、停止宣言が無い計画には入れない (試し実行まで)。戻しのファイル置き換え
  自体は人が行う (道具は既存ファイルを上書きしない)。
- まだ無い物: 計画を実際に走らせるランナーの常駐接続と、二重書きそのものの書き込み経路 (C-12 の切り替えと
  合わせて入れる)。本書の範囲は判断・時刻・計画の自動化までで、本番 DB には触らない。

## テスト

| ファイル | 確かめること | 回し方 |
|---|---|---|
| `src/db/copy/copy-engine.test.ts` | SQLite → SQLite の写し・試し実行・断り (空でない写す先・型と NUL と範囲と順番・台帳の遅れ・知らない表)・確かめ (JSON の鍵の順番)・BLOB・GLab の時刻 | いつもの実行 |
| `src/db/copy/copy-plan.test.ts` | 計画が凍結した Postgres の baseline と同じ表・列・型。親が先の並び。rowid と台帳の鍵の扱い | いつもの実行 |
| `src/db/copy/copy-tool.test.ts` | 引数と URL の守り、保管庫の一覧、scan、サービスのコードから読み込まないこと | いつもの実行 |
| `native/tests/db_migration_test.cpp` | C-11 の段階遷移の守り (読み替え条件・戻しの停止宣言)・毎晩の比較の時刻と重複防止・実行計画 (書く手の前提、URL を入れない) | native の ctest (`concordia.db_migration`) |
| `src/db/copy/db-copy.pg.test.ts` | Postgres との間の copy・試し実行と sequence の戻し・2 回目の断り・verify (jsonb の鍵の順番)・reverse の往復・NUL の断り・別の保管庫 (bytea・timestamptz・スキーマ)・pg-test のロールの断り | `npm run test:postgres` (`TEST_DATABASE_URL`)。Augur は `candidate`・`tags: ["db"]` |
