import { queryOne } from "../db/port/db-port.js";
import { execStatements, lazySchema } from "../db/port/lazy-schema.js";
import type { DbPort, DbQueryable, DbTransaction } from "../db/port/types.js";
import type { TriageCancellation } from "./triage-policy.js";
import type { TriageReport } from "./triage-report.js";
import { CONFIRMATION_SCHEMA, ConfirmationRepository, type ConfirmationProject } from "./confirmation-repository.js";

export type TriageWriteResult = "cancelled" | "changed" | "unknown";
export interface TriageProposal {
  id: string;
  date: string;
  project: string;
  bindingKey: string;
  label: string;
  items: TriageCancellation[];
}
type Decision = "pending" | "held" | "approved" | "applying" | "finished";
export interface StoredProposal {
  plan: TriageProposal;
  decision: Decision;
  actor: string | null;
  cardClaimed: boolean;
  resultClaimed: boolean;
  results: Record<string, TriageWriteResult>;
}
type DayRow = { date: string; started: number; report: string | null; delivery: "pending" | "sending" | "sent" };
type ProposalRow = { plan: string; decision: Decision; actor: string | null; results: string; card_claimed: number; result_claimed: number };

async function ensureTriageTables(db: DbQueryable): Promise<void> {
  await execStatements(db, [
    `CREATE TABLE IF NOT EXISTS actio_triage_days (
      date TEXT PRIMARY KEY, started INTEGER NOT NULL, report TEXT, delivery TEXT NOT NULL DEFAULT 'pending'
    )`,
    `CREATE TABLE IF NOT EXISTS actio_triage_proposals (
      id TEXT PRIMARY KEY, date TEXT NOT NULL, plan TEXT NOT NULL, decision TEXT NOT NULL DEFAULT 'pending',
      actor TEXT, results TEXT NOT NULL DEFAULT '{}', question_id INTEGER UNIQUE,
      card_claimed INTEGER NOT NULL DEFAULT 0, result_claimed INTEGER NOT NULL DEFAULT 0
    )`,
    `CREATE TABLE IF NOT EXISTS actio_triage_writes (
      binding_key TEXT NOT NULL, task_id TEXT NOT NULL, revision TEXT NOT NULL,
      PRIMARY KEY (binding_key, task_id, revision)
    )`,
  ]);
}

/**
 * Owns Cc's daily reservations and human decisions. No Actio state is kept here.
 * 質問カードの行 (discord_pending_questions) は呼ぶ側が同じトランザクション (tx) で書く (claimCard・decide)。
 */
export class TriageRepository {
  private readonly schema: () => Promise<void>;
  readonly confirmations: ConfirmationRepository;

  constructor(private readonly db: DbPort) {
    this.schema = lazySchema(db, async (d) => {
      await ensureTriageTables(d);
      await execStatements(d, CONFIRMATION_SCHEMA);
    });
    this.confirmations = new ConfirmationRepository(db, this.schema);
  }

  async reserve(date: string, now: number): Promise<boolean> {
    await this.schema();
    return (await this.db.exec("INSERT INTO actio_triage_days (date, started) VALUES (?, ?) ON CONFLICT DO NOTHING", [date, now])).changes === 1;
  }

  async save(report: TriageReport, plans: readonly TriageProposal[], confirmations: readonly ConfirmationProject[] = []): Promise<void> {
    await this.schema();
    await this.db.transaction(async (tx) => {
      for (const plan of plans) {
        await tx.exec("INSERT INTO actio_triage_proposals (id, date, plan) VALUES (?, ?, ?)", [plan.id, plan.date, JSON.stringify(plan)]);
      }
      await new ConfirmationRepository(tx, async () => undefined).save(report.date, report.discoveryFailed, confirmations);
      await tx.exec("UPDATE actio_triage_days SET report = ? WHERE date = ?", [JSON.stringify(report), report.date]);
    }, { mode: "write" });
  }

  async checksheetDay(date?: string): Promise<{ date: string; discoveryFailed: boolean; ready: boolean } | null> {
    await this.schema();
    const row = date
      ? await queryOne<{ date: string }>(this.db, "SELECT date FROM actio_triage_days WHERE date = ?", [date])
      : await queryOne<{ date: string }>(this.db, "SELECT date FROM actio_triage_days ORDER BY date DESC LIMIT 1");
    if (!row) return null;
    const saved = await this.confirmations.day(row.date);
    return { date: row.date, discoveryFailed: saved?.discoveryFailed ?? false, ready: saved !== null };
  }

  async day(date?: string) {
    await this.schema();
    const row = date
      ? await queryOne<DayRow>(this.db, "SELECT * FROM actio_triage_days WHERE date = ?", [date])
      : await queryOne<DayRow>(this.db, "SELECT * FROM actio_triage_days ORDER BY date DESC LIMIT 1");
    return row ? { ...row, report: row.report ? JSON.parse(row.report) as TriageReport : null } : null;
  }

  async proposals(date: string): Promise<StoredProposal[]> {
    await this.schema();
    return (await this.db.query<ProposalRow>("SELECT * FROM actio_triage_proposals WHERE date = ? ORDER BY rowid", [date])).map(decode);
  }

  async approved(): Promise<StoredProposal[]> {
    await this.schema();
    return (await this.db.query<ProposalRow>("SELECT * FROM actio_triage_proposals WHERE decision = 'approved' ORDER BY rowid")).map(decode);
  }

  async claimApplication(id: string): Promise<boolean> {
    await this.schema();
    return (await this.db.exec("UPDATE actio_triage_proposals SET decision = 'applying' WHERE id = ? AND decision = 'approved'", [id])).changes === 1;
  }

  async claimWrite(bindingKey: string, target: TriageCancellation["task"]): Promise<boolean> {
    await this.schema();
    return (await this.db.exec("INSERT INTO actio_triage_writes (binding_key, task_id, revision) VALUES (?, ?, ?) ON CONFLICT DO NOTHING", [bindingKey, target.id, target.revision])).changes === 1;
  }

  async releaseUnchangedWrite(bindingKey: string, target: TriageCancellation["task"]): Promise<void> {
    await this.schema();
    await this.db.exec("DELETE FROM actio_triage_writes WHERE binding_key = ? AND task_id = ? AND revision = ?", [bindingKey, target.id, target.revision]);
  }

  async recordResults(id: string, results: StoredProposal["results"], done: boolean): Promise<void> {
    await this.schema();
    await this.db.exec("UPDATE actio_triage_proposals SET decision = ?, results = ? WHERE id = ? AND decision = 'applying'",
      [done ? "finished" : "applying", JSON.stringify(results), id]);
  }

  async claimDelivery(date: string): Promise<boolean> {
    await this.schema();
    return (await this.db.exec("UPDATE actio_triage_days SET delivery = 'sending' WHERE date = ? AND report IS NOT NULL AND delivery = 'pending'", [date]))
      .changes === 1;
  }

  async sent(date: string): Promise<void> {
    await this.schema();
    await this.db.exec("UPDATE actio_triage_days SET delivery = 'sent' WHERE date = ?", [date]);
  }

  /** カードを 1 回だけ取る。 質問の行は createQuestion が同じ tx で書く (DB 以外を待たない)。 */
  async claimCard(id: string, createQuestion: (tx: DbTransaction) => Promise<number>): Promise<number | null> {
    await this.schema();
    return await this.db.transaction(async (tx) => {
      const result = await tx.exec("UPDATE actio_triage_proposals SET card_claimed = 1 WHERE id = ? AND card_claimed = 0 AND decision = 'pending'", [id]);
      if (result.changes !== 1) return null;
      const question = await createQuestion(tx);
      await tx.exec("UPDATE actio_triage_proposals SET question_id = ? WHERE id = ?", [question, id]);
      return question;
    }, { mode: "write" });
  }

  async claimResultNotice(id: string): Promise<boolean> {
    await this.schema();
    return (await this.db.exec("UPDATE actio_triage_proposals SET result_claimed = 1 WHERE id = ? AND result_claimed = 0 AND decision IN ('applying', 'finished')", [id]))
      .changes === 1;
  }

  /** 判断を記録する。 回答の行は recordAnswer が同じ tx で書く (DB 以外を待たない)。 */
  async decide(question: number, actor: string, decision: "approved" | "held", recordAnswer: (tx: DbTransaction) => Promise<void>): Promise<boolean> {
    await this.schema();
    return await this.db.transaction(async (tx) => {
      const result = await tx.exec("UPDATE actio_triage_proposals SET decision = ?, actor = ? WHERE question_id = ? AND decision = 'pending'",
        [decision, actor, question]);
      if (result.changes !== 1) return false;
      await recordAnswer(tx);
      return true;
    }, { mode: "write" });
  }
}

function decode(row: ProposalRow): StoredProposal {
  return { plan: JSON.parse(row.plan) as TriageProposal, decision: row.decision, actor: row.actor, cardClaimed: row.card_claimed === 1,
    resultClaimed: row.result_claimed === 1,
    results: JSON.parse(row.results) as StoredProposal["results"] };
}
