import Database from "better-sqlite3";
import { dirname } from "node:path";
import { mkdirSync } from "node:fs";
import { applyMigrations, applyMigrationsOnPort, configureConnection } from "./schema.js";
import { purgeRetiredPersonalUsage } from "./retired-personal-usage-purge.js";
import { createSqliteDbPort } from "./port/sqlite-driver.js";
import type { DbPort } from "./port/types.js";
import { createChildLogger } from "../shared/logger.js";

const log = createChildLogger("db");

// このプロセスの Concordia の DB。 口 (port) と、 移行の間の橋渡しの同期の接続 (db) は同じ接続を指す
// (spec/design/db-port.md §5)。
let db: Database.Database | null = null;
let port: DbPort | null = null;
let opening: Promise<DbPort> | null = null;

/** WAL ファイルを checkpoint 後に切り詰める上限 (64MB)。 wal-guard.ts の警告閾値と揃える。 */
export const WAL_JOURNAL_SIZE_LIMIT_BYTES = 64 * 1024 * 1024;

function openConnection(path: string): Database.Database {
  mkdirSync(dirname(path), { recursive: true });
  const connection = new Database(path);
  applySecureDelete(connection);
  return connection;
}

/** migration の後に当てる設定と、 開くたびの掃除。 */
function finishOpening(connection: Database.Database): void {
  // WAL ファイルの上限。 既定 (-1 = 無制限) だと、 長時間リーダーに checkpoint を阻まれた
  // 間に膨らんだ WAL (2026-09-01 実測 375MB = DB 本体と同サイズ) が checkpoint 完了後も
  // 縮まず、 以降の毎コミットの自動 checkpoint 試行が数百 ms〜1 秒イベントループを止める。
  // checkpoint 完了時に 64MB まで切り詰める (spec/plan/2026-09-01-cc-event-loop-diet.md)。
  connection.pragma(`journal_size_limit = ${WAL_JOURNAL_SIZE_LIMIT_BYTES}`);
  // 撤去した経路が残した個人契約の利用枠を消す (2026-12-06 C1・C2)。 件数だけ残し、 値は出さない。
  const purged = purgeRetiredPersonalUsage(connection);
  if (purged.walCheckpointed !== null) {
    log.info(
      { siteUsageRows: purged.siteUsageRows, limitSampleRows: purged.limitSampleRows, walCheckpointed: purged.walCheckpointed },
      "retired personal usage purged",
    );
  }
}

/**
 * DB を開き、 口の上で migration を当てて口を返す (本番の起動と各 worker の入口)。 同じプロセスで 2 回目
 * からは同じ口を返す。 まだ同期で書かれた repo は `currentDb()` で同じ接続を受け取る。
 */
export function openDbPort(path: string): Promise<DbPort> {
  if (port) return Promise.resolve(port);
  opening ??= openPortOnce(path).finally(() => {
    opening = null;
  });
  return opening;
}

async function openPortOnce(path: string): Promise<DbPort> {
  const connection = openConnection(path);
  try {
    configureConnection(connection);
    const opened = createSqliteDbPort(connection);
    await applyMigrationsOnPort(opened);
    finishOpening(connection);
    db = connection;
    port = opened;
    return opened;
  } catch (error) {
    if (connection.open) connection.close();
    throw error;
  }
}

/**
 * 別のプロセス (本体とは別に動く道具・worker) が、 本体が作った DB を口で開く。 migration は当てない
 * (表の正本は本体の起動)。 本体の接続と同じく消した行をゼロ埋めし、 WAL を上限で切り詰める
 * (spec/data/log-retention.md §6.2)。 このプロセスの DB (`currentDbPort`) にはしない。
 */
export function openExistingDbPort(path: string, { readOnly = false }: { readOnly?: boolean } = {}): DbPort {
  const connection = new Database(path, { fileMustExist: true, readonly: readOnly });
  try {
    connection.pragma("busy_timeout = 5000");
    if (!readOnly) {
      applySecureDelete(connection);
      connection.pragma(`journal_size_limit = ${WAL_JOURNAL_SIZE_LIMIT_BYTES}`);
    }
    return createSqliteDbPort(connection);
  } catch (error) {
    if (connection.open) connection.close();
    throw error;
  }
}

/**
 * 同期の版 (移行の間の橋渡し)。 migration も同期で当てる。 口は同じ接続の上に作るので、
 * `currentDbPort()` も使える。 新しい入口は `openDbPort` を使うこと。
 */
export function openDb(path: string): Database.Database {
  if (db) return db;
  if (opening) throw new Error("Concordia DB is being opened through openDbPort(); do not also open it synchronously.");
  const connection = openConnection(path);
  try {
    applyMigrations(connection);
    port = createSqliteDbPort(connection);
    finishOpening(connection);
  } catch (error) {
    port = null;
    if (connection.open) connection.close();
    throw error;
  }
  db = connection;
  return connection;
}

/**
 * 消した行の中身をファイル上でゼロ埋めする (spec/data/log-retention.md §6.2)。 既定のままだと
 * DELETE / UPDATE 後も旧い値が空きページに残り、 ファイルを直接読めば取り出せる。 接続ごとの
 * 設定なので、 この DB を開く全経路 (openDb / openDbPort) で有効にする。 migration の削除にも効くよう、
 * migration より前に設定する。
 */
export function applySecureDelete(target: Database.Database): void {
  target.pragma("secure_delete = ON");
}

/** 移行の間の橋渡し: 同期の repo へ渡す接続。 口のトランザクションが開いている間に使うと DbPortMisuseError。 */
export function currentDb(): Database.Database {
  if (!db) throw new Error("Concordia DB is not open. Call openDbPort() first.");
  return db;
}

/** このプロセスの DB の口。 */
export function currentDbPort(): DbPort {
  if (!port) throw new Error("Concordia DB is not open. Call openDbPort() first.");
  return port;
}

/**
 * 閉じる。 終了の手順から同期で呼ばれるので、 接続はここで閉じる。 口は閉じた印を付けるだけで、
 * 後から届いた口の呼び出しは DbPortMisuseError になる。
 */
export function closeDb(): void {
  const closingPort = port;
  const connection = db;
  port = null;
  db = null;
  if (closingPort) void closingPort.close().catch(() => undefined);
  if (connection?.open) connection.close();
}
