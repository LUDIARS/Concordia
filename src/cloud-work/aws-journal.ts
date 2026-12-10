import { queryOne } from "../db/port/db-port.js";
import type { DbPort, DbQueryable } from "../db/port/types.js";
import type { AwsJob } from "./aws-excubitor-schema.js";
import { openAwsJournalDb } from "./aws-journal-db.js";
import type { AwsProposal, AwsRun } from "./aws-run.js";

type Stored<T> = { value: T; version: number };
type Row = { payload: string; version: number };

/** 解放を確かめた (Excubitor の解放が confirmed / not_allocated か、 投入を断られた) 行は枠を占めない。 */
function released(run: AwsRun): boolean {
  return !!run.refusal || run.job?.release === "confirmed" || run.job?.release === "not_allocated";
}

/** active と解放の時刻を書く SQL 片。 バインドは (active, active, 時刻)。 解放の時刻は最初の値を保つ。 */
const ACTIVE_AND_RELEASED = "active = ?, released_at = CASE WHEN ? = 1 THEN NULL ELSE COALESCE(released_at, ?) END";

/**
 * AWS の実行の台帳。 外部への副作用 (Excubitor への投入) より前に書く。 DB は非同期の口 (spec/design/db-port.md) で、
 * 最初に使うときに開く (表は migration。 aws-journal-db.ts)。
 *
 * 保存期間 (spec/data/log-retention.md §8.3): 解放を確かめた行は解放から 180 日で消す。 未解放・未確認の行は
 * 消さない (二重投入を防ぐ)。 提案は期限 (15 分) で消す。
 */
export class AwsJournal {
  private db: Promise<DbPort> | undefined;

  constructor(private readonly path: string, private readonly clock: () => number = Date.now) {}

  private database(): Promise<DbPort> {
    this.db ??= openAwsJournalDb(this.path).catch((error: unknown) => {
      this.db = undefined;
      throw error;
    });
    return this.db;
  }

  async close(): Promise<void> {
    const opened = this.db;
    this.db = undefined;
    await (await opened?.catch(() => null))?.close();
  }

  async get(key: string): Promise<Stored<AwsRun> | undefined> {
    return readRun(await this.database(), key);
  }

  async list(scope: string): Promise<AwsRun[]> {
    return (await (await this.database()).query<Row>("SELECT payload FROM aws_runs WHERE scope = ? ORDER BY active DESC, created_at DESC", [scope]))
      .map(row => JSON.parse(row.payload) as AwsRun);
  }

  async reserve(run: AwsRun): Promise<boolean> {
    const db = await this.database();
    // 同じ fingerprint・同じ対象の動いている行が無いことの確かめと挿入を、 書き込みのロックを先に取って直列にする。
    return db.transaction(async (tx) => {
      if (await readRun(tx, run.key)) return false;
      if (await queryOne(tx, "SELECT 1 AS present FROM aws_runs WHERE fingerprint = ?", [run.requestFingerprint])) {
        throw new Error("cloud_aws_duplicate_request");
      }
      if (await queryOne(tx, "SELECT 1 AS present FROM aws_runs WHERE target = ? AND active = 1", [run.targetId])) {
        throw new Error("cloud_aws_busy");
      }
      await tx.exec("INSERT INTO aws_runs (id, scope, target, fingerprint, created_at, active, payload) VALUES (?, ?, ?, ?, ?, 1, ?)",
        [run.key, run.scopeKey, run.targetId, run.requestFingerprint, run.createdAt, JSON.stringify(run)]);
      await tx.exec("DELETE FROM aws_proposals WHERE id = ?", [run.key]);
      return true;
    }, { mode: "write" });
  }

  async update(key: string, change: (run: AwsRun) => AwsRun): Promise<Stored<AwsRun>> {
    const db = await this.database();
    const now = this.clock();
    return db.transaction(async (tx) => {
      const current = await readRun(tx, key);
      if (!current) throw new Error("cloud_attempt_not_found");
      const next = change(current.value);
      const active = released(next) ? 0 : 1;
      await tx.exec(`UPDATE aws_runs SET payload = ?, version = version + 1, ${ACTIVE_AND_RELEASED} WHERE id = ?`,
        [JSON.stringify(next), active, active, now, key]);
      return { value: next, version: current.version + 1 };
    }, { mode: "write" });
  }

  async recordObservation(current: Stored<AwsRun>, job: AwsJob): Promise<void> {
    // An older request must never overwrite newer state, including a concurrent stop or collect.
    const value: AwsRun = { ...current.value, job, issue: undefined };
    const active = job.release === "confirmed" || job.release === "not_allocated" ? 0 : 1;
    await (await this.database()).exec(
      `UPDATE aws_runs SET payload = ?, version = version + 1, ${ACTIVE_AND_RELEASED} WHERE id = ? AND version = ?`,
      [JSON.stringify(value), active, active, this.clock(), value.key, current.version]);
  }

  async recordIssue(current: Stored<AwsRun>, issue: NonNullable<AwsRun["issue"]>): Promise<void> {
    const value = { ...current.value, issue };
    await (await this.database()).exec("UPDATE aws_runs SET payload = ?, version = version + 1 WHERE id = ? AND version = ?",
      [JSON.stringify(value), value.key, current.version]);
  }

  async propose(proposal: AwsProposal, now: number): Promise<AwsProposal> {
    const db = await this.database();
    return db.transaction(async (tx) => {
      await tx.exec("DELETE FROM aws_proposals WHERE expires_at <= ?", [now]);
      if (await readRun(tx, proposal.key)) throw new Error("cloud_attempt_conflict");
      const existing = await readProposal(tx, proposal.key, now);
      if (existing) return existing;
      const count = await queryOne<{ count: number }>(tx, "SELECT COUNT(*) AS count FROM aws_proposals WHERE session = ?", [proposal.sessionId]);
      if (Number(count?.count ?? 0) >= 10) throw new Error("cloud_aws_proposal_limit");
      await tx.exec("INSERT INTO aws_proposals (id, session, scope, expires_at, payload) VALUES (?, ?, ?, ?, ?)",
        [proposal.key, proposal.sessionId, proposal.scopeKey, proposal.expiresAt, JSON.stringify(proposal)]);
      return proposal;
    }, { mode: "write" });
  }

  async proposal(key: string, now: number): Promise<AwsProposal | undefined> {
    return readProposal(await this.database(), key, now);
  }

  async proposals(scope: string, session: string, now: number): Promise<AwsProposal[]> {
    return (await (await this.database()).query<Row>(
      "SELECT payload FROM aws_proposals WHERE scope = ? AND session = ? AND expires_at > ? ORDER BY expires_at", [scope, session, now]))
      .map(row => JSON.parse(row.payload) as AwsProposal);
  }
}

async function readRun(db: DbQueryable, key: string): Promise<Stored<AwsRun> | undefined> {
  const row = await queryOne<Row>(db, "SELECT payload, version FROM aws_runs WHERE id = ?", [key]);
  return row ? { value: JSON.parse(row.payload) as AwsRun, version: Number(row.version) } : undefined;
}

async function readProposal(db: DbQueryable, key: string, now: number): Promise<AwsProposal | undefined> {
  const row = await queryOne<Row>(db, "SELECT payload FROM aws_proposals WHERE id = ? AND expires_at > ?", [key, now]);
  return row ? JSON.parse(row.payload) as AwsProposal : undefined;
}
