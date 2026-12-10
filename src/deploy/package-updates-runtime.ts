import type { DbQueryable } from "../db/port/types.js";
import type { PackageUpdateLedger } from "./package-updates.js";

/** Durable (run_id, message_index) claim for package update notices. */
export class SqlitePackageUpdateLedger implements PackageUpdateLedger {
  constructor(private readonly db: DbQueryable) {}

  async claim(runId: string, index: number): Promise<boolean> {
    return (await this.db.exec("INSERT INTO package_update_ledger(run_id, message_index, received_at) VALUES (?, ?, ?) ON CONFLICT(run_id, message_index) DO NOTHING", [runId, index, Date.now()])).changes === 1;
  }

  async release(runId: string, index: number): Promise<void> {
    await this.db.exec("DELETE FROM package_update_ledger WHERE run_id = ? AND message_index = ?", [runId, index]);
  }
}
