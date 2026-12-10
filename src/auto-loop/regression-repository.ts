import { randomUUID } from "node:crypto";
import { queryOne } from "../db/port/db-port.js";
import { argsOf } from "../db/port/named-args.js";
import type { DbQueryable } from "../db/port/types.js";
import { inWriteTransaction } from "../db/port/write-transaction.js";
import { canReserve } from "./policy.js";
import type { RegressionResult, RegressionSchedule } from "./regression-policy.js";

export interface RegressionSource {
  sourceDay: string;
  project: string;
  repoPath: string;
  origin: string;
  merges: RegressionMerge[];
}

export interface RegressionMerge {
  id: string;
  title: string;
  revision: string;
  reference: string | null;
  category: string | null;
  teamId: string | null;
}

export interface TestArtifact {
  paths: string[];
}

export interface Regression extends RegressionSource, RegressionSchedule {
  id: string;
  reference: string;
  createdOn: string | null;
  expiresOn: string;
  artifact: TestArtifact | null;
  removedOn: string | null;
  issueDay: string | null;
  issueRef: string | null;
}

export type RegressionStage = "create" | "run" | "remove";
export interface RegressionJob {
  regressionId: string;
  stage: RegressionStage;
  key: string;
  runId: string;
  day: string;
  reservedAt: number;
}

export interface LoopCapacity {
  limit: number;
  globalLimit: number;
  globalUsed: number;
}

type RegressionRow = Omit<Regression, "artifact" | "merges"> & { artifact: string | null; merges: string };

/** 回帰の台帳の表。 auto_loop_tasks と枠を共有するので、 AutoLoopRepository の schema が一緒に用意する。 */
export const REGRESSION_SCHEMA: readonly string[] = [
  `CREATE TABLE IF NOT EXISTS auto_loop_regressions (
    id TEXT PRIMARY KEY, reference TEXT NOT NULL UNIQUE, sourceDay TEXT NOT NULL, project TEXT NOT NULL, repoPath TEXT NOT NULL,
    origin TEXT NOT NULL, merges TEXT NOT NULL,
    createdOn TEXT, expiresOn TEXT NOT NULL DEFAULT '', artifact TEXT, removedOn TEXT,
    creationPr TEXT, removalPr TEXT, lastDay TEXT, lastResult TEXT, issueDay TEXT, issueRef TEXT,
    runs INTEGER NOT NULL DEFAULT 0, maxRuns INTEGER NOT NULL DEFAULT 7
  )`,
  `CREATE TABLE IF NOT EXISTS auto_loop_regression_days (date TEXT PRIMARY KEY)`,
  `CREATE TABLE IF NOT EXISTS auto_loop_regression_jobs (
    key TEXT PRIMARY KEY, regressionId TEXT NOT NULL REFERENCES auto_loop_regressions(id),
    stage TEXT NOT NULL, runId TEXT NOT NULL UNIQUE, day TEXT NOT NULL,
    reservedAt INTEGER NOT NULL, released INTEGER NOT NULL DEFAULT 0, outcome TEXT
  )`,
  `CREATE UNIQUE INDEX IF NOT EXISTS auto_loop_regression_running
    ON auto_loop_regression_jobs(regressionId) WHERE outcome IS NULL`,
  `CREATE TABLE IF NOT EXISTS auto_loop_regression_reports (
    date TEXT NOT NULL, regressionId TEXT NOT NULL REFERENCES auto_loop_regressions(id),
    event TEXT NOT NULL, detail TEXT NOT NULL, PRIMARY KEY(date, regressionId, event)
  )`,
];

export class RegressionRepository {
  /** `schema` は表を用意する関数 (AutoLoopRepository と共有。 トランザクション内では何もしない)。 */
  constructor(private readonly db: DbQueryable, private readonly schema: () => Promise<void>) {}

  async slotsUsed(): Promise<number> {
    await this.schema();
    return (await queryOne<{ count: number }>(this.db, `SELECT
      (SELECT count(*) FROM auto_loop_tasks WHERE phase IN ('reserved','delegated','pr_submitted','stopping')) +
      (SELECT count(*) FROM auto_loop_regression_jobs WHERE outcome IS NULL AND released=0) AS count`))!.count;
  }

  async lastCollectedDay(): Promise<string | null> {
    await this.schema();
    return (await queryOne<{ day: string | null }>(this.db, "SELECT max(date) AS day FROM auto_loop_regression_days"))?.day ?? null;
  }

  async isMaintenancePr(id: string): Promise<boolean> {
    await this.schema();
    return !!(await queryOne(this.db, "SELECT 1 FROM auto_loop_regressions WHERE creationPr=? OR removalPr=?", [id, id]));
  }

  async collect(day: string, sources: readonly RegressionSource[]): Promise<void> {
    await this.schema();
    await inWriteTransaction(this.db, async (tx) => {
      const marked = await tx.exec("INSERT OR IGNORE INTO auto_loop_regression_days VALUES (?)", [day]);
      if (!marked.changes) return;
      for (const source of sources) {
        await tx.exec(`INSERT INTO auto_loop_regressions (id,reference,sourceDay,project,repoPath,origin,merges)
          VALUES (?,?,?,?,?,?,?)`, argsOf({ ...source, id: randomUUID(), reference: `${day}:${source.project}`, merges: JSON.stringify(source.merges) },
          "id", "reference", "sourceDay", "project", "repoPath", "origin", "merges"));
      }
    });
  }

  async current(): Promise<Regression[]> {
    await this.schema();
    const rows = await this.db.query<RegressionRow>("SELECT * FROM auto_loop_regressions WHERE removedOn IS NULL ORDER BY sourceDay, id");
    return rows.map(row => ({ ...row, merges: JSON.parse(row.merges) as RegressionMerge[],
      artifact: row.artifact ? JSON.parse(row.artifact) as TestArtifact : null }));
  }

  async pending(): Promise<RegressionJob[]> {
    await this.schema();
    return await this.db.query<RegressionJob>("SELECT key,regressionId,stage,runId,day,reservedAt FROM auto_loop_regression_jobs WHERE outcome IS NULL");
  }

  async reserve(job: RegressionJob, capacity: LoopCapacity): Promise<boolean> {
    await this.schema();
    return await inWriteTransaction(this.db, async (tx) => {
      const ledger = new RegressionRepository(tx, async () => undefined);
      return await ledger.hasCapacity(capacity) && await ledger.insertJob(job);
    });
  }

  private async hasCapacity(capacity: LoopCapacity): Promise<boolean> {
    return canReserve(capacity.limit, await this.slotsUsed(), capacity.globalLimit, capacity.globalUsed);
  }

  private async insertJob(job: RegressionJob): Promise<boolean> {
    return (await this.db.exec(`INSERT OR IGNORE INTO auto_loop_regression_jobs
      (key,regressionId,stage,runId,day,reservedAt) VALUES (?,?,?,?,?,?)`,
    argsOf(job, "key", "regressionId", "stage", "runId", "day", "reservedAt"))).changes === 1;
  }

  async releaseSlot(job: RegressionJob): Promise<boolean> {
    await this.schema();
    return (await this.db.exec("UPDATE auto_loop_regression_jobs SET released=1 WHERE runId=? AND released=0", [job.runId])).changes === 1;
  }

  async settle(job: RegressionJob, day: string, outcome: RegressionOutcome): Promise<void> {
    await this.schema();
    await inWriteTransaction(this.db, async (tx) => {
      const closed = await tx.exec("UPDATE auto_loop_regression_jobs SET outcome=? WHERE runId=? AND outcome IS NULL", [outcome.kind, job.runId]);
      if (!closed.changes) return;
      if (outcome.kind === "created") {
        await tx.exec("UPDATE auto_loop_regressions SET artifact=?,createdOn=?,expiresOn=?,creationPr=?,maxRuns=? WHERE id=?",
          [JSON.stringify(outcome.artifact), outcome.createdOn, outcome.expiresOn, outcome.pr, outcome.maxRuns, job.regressionId]);
      } else if (outcome.kind === "removed") {
        await tx.exec("UPDATE auto_loop_regressions SET removedOn=?,removalPr=? WHERE id=?", [day, outcome.pr, job.regressionId]);
      } else if (job.stage === "run") {
        await tx.exec(`UPDATE auto_loop_regressions SET lastDay=?,lastResult=?,
          runs=runs+CASE WHEN ? IN ('passed','failed') THEN 1 ELSE 0 END,
          issueDay=CASE WHEN ?='failed' THEN coalesce(issueDay,?) ELSE issueDay END WHERE id=?`,
        [job.day, outcome.kind, outcome.kind, outcome.kind, job.day, job.regressionId]);
      }
      await new RegressionRepository(tx, async () => undefined).report(job.regressionId, day, `${job.key}:result`, outcome.detail);
    });
  }

  async recordIssue(regression: Regression, reference: string, day: string): Promise<void> {
    await this.schema();
    await inWriteTransaction(this.db, async (tx) => {
      const updated = await tx.exec("UPDATE auto_loop_regressions SET issueRef=? WHERE id=? AND issueRef IS NULL", [reference, regression.id]);
      if (updated.changes) await new RegressionRepository(tx, async () => undefined).report(regression.id, day, "issue", `回帰の不具合を Actio に記録 ${reference}`);
    });
  }

  async report(id: string, day: string, event: string, detail: string): Promise<void> {
    await this.schema();
    await this.db.exec("INSERT OR IGNORE INTO auto_loop_regression_reports VALUES (?,?,?,?)", [day, id, event, detail]);
  }
}

export type RegressionOutcome =
  | { kind: "created"; detail: string; pr: string; artifact: TestArtifact; createdOn: string; expiresOn: string; maxRuns: number }
  | { kind: "removed"; detail: string; pr: string }
  | { kind: RegressionResult; detail: string };
