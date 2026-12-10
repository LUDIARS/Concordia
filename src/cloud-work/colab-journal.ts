import { existsSync } from "node:fs";

import { queryOne } from "../db/port/db-port.js";
import type { DbPort, DbQueryable } from "../db/port/types.js";
import type { ColabArtifacts, ColabReport } from "./colab-result.js";
import type { ColabRun } from "./colab-run.js";
import { colabJournalPath, openColabJournalDb } from "./colab-journal-db.js";

export const COLAB_LEASE_MS = 60_000;
type Stored = { payload: string; lease_owner: string; lease_until: number };

/**
 * Colab の実行の台帳。 lease (`lease_owner`・`lease_until`) で 1 つの run を 1 つの持ち主だけが進める。 DB は非同期の口
 * (spec/design/db-port.md) で、 最初に使うときに開く (表は migration。 colab-journal-db.ts)。
 *
 * 保存期間 (spec/data/log-retention.md §8.4): 解放した行は解放から 180 日で消す。 動いている行 (`active = 1`) は消さない。
 */
export class ColabJournal {
  private db: Promise<DbPort> | undefined;

  constructor(private readonly root: string) {}

  private database(): Promise<DbPort> {
    this.db ??= openColabJournalDb(this.root).catch((error: unknown) => {
      this.db = undefined;
      throw error;
    });
    return this.db;
  }

  async close(): Promise<void> {
    const opening = this.db;
    this.db = undefined;
    await (await opening?.catch(() => null))?.close();
  }

  async get(key: string): Promise<ColabRun | undefined> {
    return readRun(await this.database(), key);
  }

  async list(scope: string): Promise<ColabRun[]> {
    const rows = await (await this.database()).query<Stored>(
      "SELECT payload FROM runs WHERE owner_scope = ? ORDER BY created_at DESC LIMIT 50", [scope]);
    return rows.map(row => JSON.parse(row.payload) as ColabRun);
  }

  async reserve(run: ColabRun, scope: string, owner: string, now: number): Promise<"reserved" | "existing" | "busy"> {
    const db = await this.database();
    return db.transaction(async (tx) => {
      if (await queryOne(tx, "SELECT 1 AS present FROM runs WHERE id = ?", [run.key])) return "existing";
      if (await queryOne(tx, "SELECT 1 AS present FROM runs WHERE active = 1")) return "busy";
      if (await queryOne(tx, "SELECT 1 AS present FROM runs WHERE fingerprint = ?", [run.requestFingerprint])) {
        throw new Error("cloud_colab_duplicate_request");
      }
      await tx.exec(`INSERT INTO runs (id, fingerprint, owner_scope, payload, active, lease_owner, lease_until, created_at)
        VALUES (?, ?, ?, ?, 1, ?, ?, ?)`,
      [run.key, run.requestFingerprint, scope, JSON.stringify(run), owner, now + COLAB_LEASE_MS, now]);
      return "reserved" as const;
    }, { mode: "write" });
  }

  async claimRecovery(owner: string, now: number, key?: string): Promise<ColabRun | undefined> {
    // 起動時の復旧は、 台帳がまだ無ければ作らない。
    if (!this.db && !existsSync(colabJournalPath(this.root))) return undefined;
    const db = await this.database();
    return db.transaction(async (tx) => {
      const row = await queryOne<Stored>(tx,
        "SELECT payload, lease_owner, lease_until FROM runs WHERE active = 1 AND (CAST(? AS TEXT) IS NULL OR id = ?)", [key ?? null, key ?? null]);
      if (!row || row.lease_owner !== owner && Number(row.lease_until) > now) return undefined;
      const run = JSON.parse(row.payload) as ColabRun;
      await tx.exec("UPDATE runs SET lease_owner = ?, lease_until = ? WHERE id = ?", [owner, now + COLAB_LEASE_MS, run.key]);
      return run;
    }, { mode: "write" });
  }

  async renew(run: ColabRun, owner: string, now: number): Promise<boolean> {
    return (await (await this.database()).exec(
      "UPDATE runs SET lease_until = ? WHERE id = ? AND active = 1 AND lease_owner = ? AND lease_until > ?",
      [now + COLAB_LEASE_MS, run.key, owner, now])).changes === 1;
  }

  async save(run: ColabRun, owner: string, now: number): Promise<void> {
    const db = await this.database();
    await db.transaction(async (tx) => {
      if (run.site && (await readRun(tx, run.key))?.site?.stopRequested) run.site.stopRequested = true;
      const active = run.resourceRelease === "released" ? 0 : 1;
      const changed = (await tx.exec(
        `UPDATE runs SET payload = ?, active = ?, released_at = CASE WHEN ? = 1 THEN NULL ELSE COALESCE(released_at, ?) END
          WHERE id = ? AND active = 1 AND lease_owner = ? AND lease_until > ?`,
        [JSON.stringify(run), active, active, now, run.key, owner, now])).changes;
      if (!changed) throw new Error("cloud_colab_ownership_lost");
    }, { mode: "write" });
  }

  async requestSiteStop(key: string): Promise<ColabRun> {
    const db = await this.database();
    return db.transaction(async (tx) => {
      const run = await readRun(tx, key);
      if (!run?.site) throw new Error("cloud_attempt_not_found");
      if (run.resourceRelease !== "released") {
        run.site.stopRequested = true;
        await tx.exec("UPDATE runs SET payload = ? WHERE id = ?", [JSON.stringify(run), key]);
      }
      return run;
    }, { mode: "write" });
  }

  async recordSiteReport(key: string, report: ColabReport): Promise<void> {
    const db = await this.database();
    await db.transaction(async (tx) => {
      const run = await readRun(tx, key);
      if (!run?.site || run.resourceRelease !== "released") throw new Error("cloud_colab_collection_unready");
      if (!run.workerReport) {
        run.workerReport = report;
        await tx.exec("UPDATE runs SET payload = ? WHERE id = ?", [JSON.stringify(run), key]);
      }
    }, { mode: "write" });
  }

  async verify(key: string, verified: ColabArtifacts): Promise<ColabRun> {
    const db = await this.database();
    return db.transaction(async (tx) => {
      const run = await readRun(tx, key);
      if (!run || run.resourceRelease !== "released") throw new Error("cloud_colab_collection_unready");
      if (!run.verified) {
        run.verified = verified;
        run.error = null;
        await tx.exec("UPDATE runs SET payload = ? WHERE id = ?", [JSON.stringify(run), key]);
      }
      return run;
    }, { mode: "write" });
  }

  async quality(key: string, quality: "accepted" | "rejected"): Promise<ColabRun> {
    const db = await this.database();
    return db.transaction(async (tx) => {
      const run = await readRun(tx, key);
      if (!run) throw new Error("cloud_attempt_not_found");
      if (!run.verified || run.resourceRelease !== "released") throw new Error("cloud_colab_quality_unready");
      run.quality = quality;
      await tx.exec("UPDATE runs SET payload = ? WHERE id = ?", [JSON.stringify(run), key]);
      return run;
    }, { mode: "write" });
  }
}

async function readRun(db: DbQueryable, key: string): Promise<ColabRun | undefined> {
  const row = await queryOne<Stored>(db, "SELECT payload FROM runs WHERE id = ?", [key]);
  return row ? JSON.parse(row.payload) as ColabRun : undefined;
}
