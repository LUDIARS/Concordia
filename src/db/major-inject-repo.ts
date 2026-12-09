import { inWriteTransaction, queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";
import { MajorInjectHistoryRepo } from "./major-inject-history-repo.js";

export interface MajorInjectOverride {
  target_id: string;
  content: string;
  updated_at: number;
}

/** Only catalog-approved IDs reach this repository. Business validation lives above storage. */
export class MajorInjectRepo {
  readonly history: MajorInjectHistoryRepo;
  constructor(private readonly db: DbQueryable) { this.history = new MajorInjectHistoryRepo(db); }

  get(targetId: string): Promise<MajorInjectOverride | null> {
    return queryOne<MajorInjectOverride>(this.db, "SELECT target_id, content, updated_at FROM major_inject_overrides WHERE target_id = ?", [targetId]);
  }

  /** 上書きの全件 (エディタが同期で引く写しを作る)。 */
  all(): Promise<MajorInjectOverride[]> {
    return this.db.query<MajorInjectOverride>("SELECT target_id, content, updated_at FROM major_inject_overrides");
  }

  async set(targetId: string, content: string): Promise<MajorInjectOverride> {
    const now = Date.now();
    await this.db.exec(`INSERT INTO major_inject_overrides(target_id, content, updated_at) VALUES (?, ?, ?)
      ON CONFLICT(target_id) DO UPDATE SET content=excluded.content, updated_at=excluded.updated_at`, [targetId, content, now]);
    return (await this.get(targetId))!;
  }

  async delete(targetId: string): Promise<void> {
    await this.db.exec("DELETE FROM major_inject_overrides WHERE target_id = ?", [targetId]);
  }

  /** 書き込みのトランザクション。 work には tx の上の repo (history も同じ tx) を渡す。 */
  transaction<T>(work: (repo: MajorInjectRepo, tx: DbQueryable) => Promise<T>): Promise<T> {
    return inWriteTransaction(this.db, (tx) => work(tx === this.db ? this : new MajorInjectRepo(tx), tx));
  }
}
