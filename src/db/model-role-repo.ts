/** Adopted snapshots, history and daily ownership. No provider I/O in transactions. */
import type { DbQueryable } from "./port/types.js";
import { inWriteTransaction, queryOne } from "./port/db-port.js";
import type { RoleSnapshot } from "../model-catalog/role-policy.js";

export class ModelRoleRepo {
  constructor(private readonly db: DbQueryable,
    /** 既定に従うテンプレートのモデルを動かす (採用と同じ書き込みのトランザクションの tx で書く)。 */
    private readonly followTemplates?: (tx: DbQueryable, before: RoleSnapshot, next: RoleSnapshot) => Promise<void>) {}
  async find(provider: string, role: string): Promise<RoleSnapshot | null> {
    const row = await queryOne<{ snapshot_json: string }>(this.db, "SELECT snapshot_json FROM model_role_snapshots WHERE provider=? AND role=?", [provider, role]);
    return row ? JSON.parse(row.snapshot_json) as RoleSnapshot : null;
  }
  async list(): Promise<RoleSnapshot[]> {
    return (await this.db.query<{ snapshot_json: string }>("SELECT snapshot_json FROM model_role_snapshots ORDER BY provider,role"))
      .map((row) => JSON.parse(row.snapshot_json) as RoleSnapshot);
  }
  async seed(snapshot: RoleSnapshot): Promise<void> {
    await this.db.exec("INSERT INTO model_role_snapshots(provider,role,revision,snapshot_json) VALUES(?,?,?,?) ON CONFLICT DO NOTHING", [snapshot.provider, snapshot.role, snapshot.revision, JSON.stringify(snapshot)]);
  }
  async refreshStatus(): Promise<{day:string;status:string;attempts:number;reason:string | null} | null> {
    return (await queryOne<{day:string;status:string;attempts:number;reason:string | null}>(this.db, "SELECT day,status,attempts,reason FROM model_refresh_days ORDER BY day DESC LIMIT 1")) ?? null;
  }
  adopt(expectedRevision: string, next: RoleSnapshot, reason: string, nowMs: number): Promise<boolean> {
    return inWriteTransaction(this.db, async (tx) => {
      const before = await new ModelRoleRepo(tx).find(next.provider, next.role);
      if (!before || before.revision !== expectedRevision) return false;
      const changed = (await tx.exec("UPDATE model_role_snapshots SET revision=?,snapshot_json=? WHERE provider=? AND role=? AND revision=?", [next.revision, JSON.stringify(next), next.provider, next.role, expectedRevision])).changes;
      if (!changed) return false;
      // Only default-following standard templates still at the previous pointer
      // move. Explicit template pins and every running session retain their model.
      await this.followTemplates?.(tx, before, next);
      await tx.exec("INSERT INTO model_role_history(provider,role,revision,before_json,after_json,reason,created_at) VALUES(?,?,?,?,?,?,?)", [next.provider, next.role, next.revision, JSON.stringify(before), JSON.stringify(next), reason, nowMs]);
      return true;
    });
  }
  async rollback(provider: string, role: string, historicalRevision: string, revision: string, nowMs: number): Promise<boolean> {
    const historical = await queryOne<{ after_json: string }>(this.db, "SELECT after_json FROM model_role_history WHERE provider=? AND role=? AND revision=?", [provider, role, historicalRevision]);
    const current = await this.find(provider, role);
    if (!historical || !current) return false;
    const snapshot = JSON.parse(historical.after_json) as RoleSnapshot;
    return this.adopt(current.revision, { ...snapshot, revision, pinned: true }, "explicit_rollback", nowMs);
  }
  claim(day: string, owner: string, nowMs: number, leaseMs: number): Promise<boolean> {
    return inWriteTransaction(this.db, async (tx) => {
      await tx.exec("INSERT INTO model_refresh_days(day,status,owner,lease_until,attempts) VALUES(?,'pending','',0,0) ON CONFLICT DO NOTHING", [day]);
      return (await tx.exec("UPDATE model_refresh_days SET owner=?,lease_until=?,status='running',attempts=attempts+1 WHERE day=? AND status!='done' AND lease_until<=? AND attempts<3", [owner, nowMs + leaseMs, day, nowMs])).changes === 1;
    });
  }
  async owns(day: string, owner: string, nowMs: number): Promise<boolean> {
    return !!(await queryOne(this.db, "SELECT day FROM model_refresh_days WHERE day=? AND owner=? AND lease_until>? AND status='running'", [day, owner, nowMs]));
  }
  async finish(day: string, owner: string, nowMs: number, reason: string, ok: boolean): Promise<void> {
    await this.db.exec("UPDATE model_refresh_days SET status=?,reason=?,lease_until=? WHERE day=? AND owner=? AND status='running'", [ok ? "done" : "failed", reason, ok ? 0 : nowMs + 15 * 60_000, day, owner]);
  }
}
