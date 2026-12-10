/** Resident lease and pre-delivery request receipts. All reservations use SQLite CAS. */
import type { DbQueryable } from "../../db/port/types.js";
import { inWriteTransaction, queryOne } from "../../db/port/db-port.js";
import type { ResidentChild } from "./lifecycle-policy.js";
export interface ResidentReceipt { parent_id: string; request_key: string; child_id: string;
  generation: string; run_id: string; delivery: "prepared" | "delivered" | "unknown" | "result" | "failed"; reason?:string | null; }
export class ResidentSidecarRepo {
  constructor(private readonly db: DbQueryable) {}
  async findByParent(parent: string): Promise<ResidentChild | null> {
    return (await queryOne<ResidentChild>(this.db, "SELECT * FROM resident_sidecars WHERE parent_id=? AND state!='closed' ORDER BY created_at DESC LIMIT 1", [parent])) ?? null;
  }
  async list(): Promise<ResidentChild[]> { return await this.db.query<ResidentChild>("SELECT * FROM resident_sidecars WHERE state!='closed'"); }
  async receipt(parent: string, key: string): Promise<ResidentReceipt | null> {
    return (await queryOne<ResidentReceipt>(this.db, "SELECT * FROM resident_sidecar_requests WHERE parent_id=? AND request_key=?", [parent, key])) ?? null;
  }
  reserve(child: ResidentChild, receipt: ResidentReceipt, nowMs: number, prepareRun?: () => void): Promise<boolean> {
    return inWriteTransaction(this.db, async (tx) => {
      const repo = new ResidentSidecarRepo(tx);
      if (await repo.receipt(receipt.parent_id, receipt.request_key)) return false;
      if (child.state === "starting") {
        if (await repo.findByParent(child.parent_id)) return false;
        await tx.exec("INSERT INTO resident_sidecars(id,parent_id,generation,repo_path,organization,provider,model,state,child_session_id,current_run_id,branch,created_at) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)", [child.id,child.parent_id,child.generation,child.repo_path,child.organization,child.provider,child.model,child.state,null,child.current_run_id,child.branch,nowMs]);
      } else {
        const changed = (await tx.exec("UPDATE resident_sidecars SET state='busy',current_run_id=? WHERE id=? AND generation=? AND state='idle'", [receipt.run_id,child.id,child.generation])).changes;
        if (!changed) return false;
      }
      prepareRun?.();
      await tx.exec("INSERT INTO resident_sidecar_requests(parent_id,request_key,child_id,generation,run_id,delivery) VALUES(?,?,?,?,?,'prepared')", [receipt.parent_id,receipt.request_key,receipt.child_id,receipt.generation,receipt.run_id]);
      return true;
    });
  }
  async attach(id: string, generation: string, runId: string, sessionId: string): Promise<boolean> {
    return (await this.db.exec("UPDATE resident_sidecars SET child_session_id=?,state='busy' WHERE id=? AND generation=? AND current_run_id=? AND state='starting'", [sessionId,id,generation,runId])).changes === 1;
  }
  async delivery(parent: string, key: string, state: ResidentReceipt["delivery"]): Promise<void> {
    await this.db.exec("UPDATE resident_sidecar_requests SET delivery=? WHERE parent_id=? AND request_key=? AND delivery!='result'", [state,parent,key]);
  }
  result(runId: string, generation: string): Promise<boolean> {
    return inWriteTransaction(this.db, async (tx) => {
      const changed = (await tx.exec("UPDATE resident_sidecars SET state='idle' WHERE current_run_id=? AND generation=? AND state='busy'", [runId,generation])).changes;
      if (!changed) return false;
      await tx.exec("UPDATE resident_sidecar_requests SET delivery='result' WHERE run_id=? AND generation=?", [runId,generation]);
      return true;
    });
  }
  async failRequest(parent:string,key:string,reason:string): Promise<void> {
    await this.db.exec("UPDATE resident_sidecar_requests SET delivery='failed',reason=? WHERE parent_id=? AND request_key=? AND delivery IN ('prepared','result')", [reason,parent,key]);
  }
  async close(id: string, generation: string, closed: boolean, reason: string): Promise<void> {
    await this.db.exec("UPDATE resident_sidecars SET state=?,close_reason=? WHERE id=? AND generation=? AND state!='closed'", [closed ? "closed" : "closing",reason,id,generation]);
  }
}
