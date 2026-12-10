import { dialectOf } from "../db/port/dialect.js";
import type { DbQueryable } from "../db/port/types.js";
import { createsFirstUseTables } from "../db/port/lazy-schema.js";
import { queryOne } from "../db/port/db-port.js";
import { inWriteTransaction } from "../db/port/write-transaction.js";
import { argsOf } from "../db/port/named-args.js";
import type { Chore, ChoreStatus } from "./domain.js";

/** Owns the durable chore ledger; every transition is compare-and-swap. */
export class ChoresRepository {
  private constructor(private readonly db: DbQueryable) {}

  /** 表を用意してから作る。 */
  static async open(db: DbQueryable): Promise<ChoresRepository> {
    // 表の正本は migration 181 (SQLite) と Postgres の baseline。 ここで作るのは SQLite だけ (spec/design/db-port.md §15.7)。
    if (!createsFirstUseTables(db)) return new ChoresRepository(db);
    await db.exec(`CREATE TABLE IF NOT EXISTS chore_runs (
      id TEXT PRIMARY KEY, request_key TEXT NOT NULL UNIQUE, prompt TEXT NOT NULL,
      provider TEXT NOT NULL, status TEXT NOT NULL, cwd TEXT NOT NULL,
      output TEXT NOT NULL DEFAULT '', error TEXT, spawn_id TEXT,
      created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL,
      revision INTEGER NOT NULL DEFAULT 1, delivered_revision INTEGER NOT NULL DEFAULT 0,
      discord_message_id TEXT
    )`);
    await db.exec("CREATE INDEX IF NOT EXISTS chore_runs_status ON chore_runs(status, created_at)");
    return new ChoresRepository(db);
  }
  async find(id: string): Promise<Chore | null> {
    return (await queryOne<Chore>(this.db, "SELECT * FROM chore_runs WHERE id = ?", [id])) ?? null;
  }
  async byRequest(key: string): Promise<Chore | null> {
    return (await queryOne<Chore>(this.db, "SELECT * FROM chore_runs WHERE request_key = ?", [key])) ?? null;
  }
  async list(): Promise<Chore[]> {
    return await this.db.query<Chore>("SELECT * FROM chore_runs ORDER BY created_at DESC, id DESC LIMIT 100");
  }
  async undelivered(): Promise<Chore[]> {
    return await this.db.query<Chore>("SELECT * FROM chore_runs WHERE status NOT IN ('queued','running') AND delivered_revision < revision ORDER BY created_at LIMIT 50");
  }
  async enqueue(row: Chore): Promise<Chore> {
    return await inWriteTransaction(this.db, async (tx) => {
      const repo = new ChoresRepository(tx);
      const existing = await repo.byRequest(row.request_key);
      if (existing) {
        if (existing.prompt !== row.prompt || existing.provider !== row.provider) throw new Error("受付キーが別の依頼で使用されています。");
        return existing;
      }
      const count = await queryOne<{ n: number }>(tx, "SELECT count(*) AS n FROM chore_runs WHERE status IN ('queued','running')");
      if ((count?.n ?? 0) >= 20) throw new Error("雑務の待ち行列が満杯です。");
      await tx.exec(`INSERT INTO chore_runs (id,request_key,prompt,provider,status,cwd,created_at,updated_at)
        VALUES (?,?,?,?,?,?,?,?)`, argsOf(row, "id", "request_key", "prompt", "provider", "status", "cwd", "created_at", "updated_at"));
      return row;
    });
  }
  async claim(now: number): Promise<Chore | null> {
    return await inWriteTransaction(this.db, async (tx) => {
      const repo = new ChoresRepository(tx);
      // A different/previous process may still own an execution. Never replay it.
      if (await queryOne(tx, "SELECT 1 FROM chore_runs WHERE status = 'running' LIMIT 1")) return null;
      const row = await queryOne<Chore>(tx, "SELECT * FROM chore_runs WHERE status = 'queued' ORDER BY created_at, id LIMIT 1");
      if (!row) return null;
      return await repo.transition(row, "running", now);
    });
  }
  async transition(row: Chore, status: ChoreStatus, now: number, fields: { output?: string; error?: string | null; spawn_id?: string | null } = {}): Promise<Chore | null> {
    const next = { ...row, ...fields, status, updated_at: now };
    const result = await this.db.exec(`UPDATE chore_runs SET status=?, output=?, error=?,
      spawn_id=?, updated_at=?, revision=revision+1 WHERE id=? AND revision=?`, argsOf(next, "status", "output", "error", "spawn_id", "updated_at", "id", "revision"));
    return result.changes === 1 ? await this.find(row.id) : null;
  }
  async expireBefore(deadline: number, now: number): Promise<void> {
    await this.db.exec(`UPDATE chore_runs SET status='interrupted', error='実行結果が不明です。作業ディレクトリと残存プロセスを確認してください。',
      updated_at=?, revision=revision+1 WHERE status='running' AND updated_at < ?`, [now, deadline]);
  }
  async delivered(id: string, revision: number, messageId: string): Promise<void> {
    await this.db.exec(`UPDATE chore_runs SET discord_message_id=?, delivered_revision=${dialectOf(this.db).greater("delivered_revision", "?")}
      WHERE id=? AND revision>=?`, [messageId, revision, id, revision]);
  }
}
