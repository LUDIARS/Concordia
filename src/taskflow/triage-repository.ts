import type { Database } from "better-sqlite3";
import type { TriageCancellation } from "./triage-policy.js";
import type { TriageReport } from "./triage-report.js";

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

/** Owns Cc's daily reservations and human decisions. No Actio state is kept here. */
export class TriageRepository {
  constructor(private readonly db: Database) {
    db.exec(`
      CREATE TABLE IF NOT EXISTS actio_triage_days (
        date TEXT PRIMARY KEY, started INTEGER NOT NULL, report TEXT, delivery TEXT NOT NULL DEFAULT 'pending'
      );
      CREATE TABLE IF NOT EXISTS actio_triage_proposals (
        id TEXT PRIMARY KEY, date TEXT NOT NULL, plan TEXT NOT NULL, decision TEXT NOT NULL DEFAULT 'pending',
        actor TEXT, results TEXT NOT NULL DEFAULT '{}', question_id INTEGER UNIQUE,
        card_claimed INTEGER NOT NULL DEFAULT 0, result_claimed INTEGER NOT NULL DEFAULT 0
      );
      CREATE TABLE IF NOT EXISTS actio_triage_writes (
        binding_key TEXT NOT NULL, task_id TEXT NOT NULL, revision TEXT NOT NULL,
        PRIMARY KEY (binding_key, task_id, revision)
      );
    `);
  }

  reserve(date: string, now: number): boolean {
    return this.db.prepare("INSERT OR IGNORE INTO actio_triage_days (date, started) VALUES (?, ?)").run(date, now).changes === 1;
  }

  save(report: TriageReport, plans: readonly TriageProposal[]): void {
    this.db.transaction(() => {
      const insert = this.db.prepare("INSERT INTO actio_triage_proposals (id, date, plan) VALUES (?, ?, ?)");
      for (const plan of plans) insert.run(plan.id, plan.date, JSON.stringify(plan));
      this.db.prepare("UPDATE actio_triage_days SET report = ? WHERE date = ?").run(JSON.stringify(report), report.date);
    })();
  }

  day(date?: string) {
    const row = (date ? this.db.prepare("SELECT * FROM actio_triage_days WHERE date = ?").get(date)
      : this.db.prepare("SELECT * FROM actio_triage_days ORDER BY date DESC LIMIT 1").get()) as DayRow | undefined;
    return row ? { ...row, report: row.report ? JSON.parse(row.report) as TriageReport : null } : null;
  }

  proposals(date: string): StoredProposal[] {
    return (this.db.prepare("SELECT * FROM actio_triage_proposals WHERE date = ? ORDER BY rowid").all(date) as ProposalRow[]).map(decode);
  }

  approved(): StoredProposal[] {
    return (this.db.prepare("SELECT * FROM actio_triage_proposals WHERE decision = 'approved' ORDER BY rowid").all() as ProposalRow[]).map(decode);
  }

  claimApplication(id: string): boolean {
    return this.db.prepare("UPDATE actio_triage_proposals SET decision = 'applying' WHERE id = ? AND decision = 'approved'").run(id).changes === 1;
  }

  claimWrite(bindingKey: string, target: TriageCancellation["task"]): boolean {
    return this.db.prepare("INSERT OR IGNORE INTO actio_triage_writes VALUES (?, ?, ?)")
      .run(bindingKey, target.id, target.revision).changes === 1;
  }

  releaseUnchangedWrite(bindingKey: string, target: TriageCancellation["task"]): void {
    this.db.prepare("DELETE FROM actio_triage_writes WHERE binding_key = ? AND task_id = ? AND revision = ?")
      .run(bindingKey, target.id, target.revision);
  }

  recordResults(id: string, results: StoredProposal["results"], done: boolean): void {
    this.db.prepare("UPDATE actio_triage_proposals SET decision = ?, results = ? WHERE id = ? AND decision = 'applying'")
      .run(done ? "finished" : "applying", JSON.stringify(results), id);
  }

  claimDelivery(date: string): boolean {
    return this.db.prepare("UPDATE actio_triage_days SET delivery = 'sending' WHERE date = ? AND report IS NOT NULL AND delivery = 'pending'")
      .run(date).changes === 1;
  }

  sent(date: string): void {
    this.db.prepare("UPDATE actio_triage_days SET delivery = 'sent' WHERE date = ?").run(date);
  }

  claimCard(id: string, createQuestion: () => number): number | null {
    return this.db.transaction(() => {
      const result = this.db.prepare("UPDATE actio_triage_proposals SET card_claimed = 1 WHERE id = ? AND card_claimed = 0 AND decision = 'pending'").run(id);
      if (result.changes !== 1) return null;
      const question = createQuestion();
      this.db.prepare("UPDATE actio_triage_proposals SET question_id = ? WHERE id = ?").run(question, id);
      return question;
    })();
  }

  claimResultNotice(id: string): boolean {
    return this.db.prepare("UPDATE actio_triage_proposals SET result_claimed = 1 WHERE id = ? AND result_claimed = 0 AND decision IN ('applying', 'finished')")
      .run(id).changes === 1;
  }

  decide(question: number, actor: string, decision: "approved" | "held", recordAnswer: () => void): boolean {
    return this.db.transaction(() => {
      const result = this.db.prepare("UPDATE actio_triage_proposals SET decision = ?, actor = ? WHERE question_id = ? AND decision = 'pending'")
        .run(decision, actor, question);
      if (result.changes !== 1) return false;
      recordAnswer();
      return true;
    })();
  }
}

function decode(row: ProposalRow): StoredProposal {
  return { plan: JSON.parse(row.plan) as TriageProposal, decision: row.decision, actor: row.actor, cardClaimed: row.card_claimed === 1,
    resultClaimed: row.result_claimed === 1,
    results: JSON.parse(row.results) as StoredProposal["results"] };
}
