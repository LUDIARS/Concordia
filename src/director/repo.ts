import { dialectOf } from "../db/port/dialect.js";
import type { DbQueryable } from "../db/port/types.js";
import { queryOne } from "../db/port/db-port.js";
import { inWriteTransaction } from "../db/port/write-transaction.js";
import type { GeniusCard } from "../inquiry/genius-client.js";
import type {
  DirectorCase,
  DirectorCaseDetail,
  DirectorDecisionRecord,
  DirectorStep,
  DirectorStepSummary,
  DirectorStepStatus,
  DirectorIssueSignals,
} from "./types.js";

interface DirectorCaseRow extends DirectorCase {}

interface DirectorStepRow extends DirectorStep {}

interface DirectorStepSummaryRow extends DirectorStepSummary {
  case_id: string;
}

type DirectorIssueSignalRows = Omit<DirectorIssueSignals, "team_id" | "days" | "generated_at">;

interface DirectorDecisionRow {
  id: string;
  case_id: string;
  step_id: string;
  kind: DirectorDecisionRecord["kind"];
  question: string;
  facts_json: string;
  options_json: string;
  impact: string;
  decision: DirectorDecisionRecord["decision"];
  instruction: string;
  genius_available: number;
  genius_cards_json: string;
  created_at: number;
  plan_version: number | null;
  plan_md_ref: string | null;
  pending_question_id: number | null;
  human_answer: string | null;
  human_answered_at: number | null;
}

export class DirectorRepo {
  constructor(private readonly db: DbQueryable) {}

  async createCase(input: DirectorCase, steps: DirectorStep[]): Promise<DirectorCaseDetail> {
    await inWriteTransaction(this.db, async (tx) => {
      const repo = new DirectorRepo(tx);
      await tx.exec(`
        INSERT INTO director_cases(id, title, goal, project, session_id, team_id, created_at, updated_at)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?)
      `, [input.id, input.title, input.goal, input.project, input.session_id, input.team_id, input.created_at, input.updated_at]);
      for (const step of steps) await repo.insertStepRow(step);
    });
    return { case: input, steps, decisions: [] };
  }

  /** director_steps への行追加の単一実装 (createCase / appendStep が共有する)。 */
  private async insertStepRow(step: DirectorStep): Promise<void> {
    await this.db.exec(`
      INSERT INTO director_steps(
        id, case_id, sequence, kind, title, status, task_path, delegation_run_id,
        local_pr_id, confirm_run_id, handoff_note, created_at, updated_at
      ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
    `, [step.id, step.case_id, step.sequence, step.kind, step.title, step.status, step.task_path,
      step.delegation_run_id, step.local_pr_id, step.confirm_run_id, step.handoff_note,
      step.created_at, step.updated_at]);
  }

  /**
   * 既存 case への step 追加 (spec/feature/director-workflow.md §3)。
   * sequence は transaction 内で末尾採番する (入力型に持たせない)。
   */
  async appendStep(step: Omit<DirectorStep, "sequence">): Promise<DirectorStep | null> {
    return await inWriteTransaction(this.db, async (tx) => {
      const repo = new DirectorRepo(tx);
      if (!await repo.findCase(step.case_id)) return null;
      const next = (await queryOne<{ next: number }>(tx, `SELECT COALESCE(MAX(sequence), 0) + 1 AS next FROM director_steps WHERE case_id = ?`, [step.case_id]))!.next;
      const resolved: DirectorStep = { ...step, sequence: next };
      await repo.insertStepRow(resolved);
      await tx.exec(`UPDATE director_cases SET updated_at = ${dialectOf(tx).greater("updated_at", "?")} WHERE id = ?`, [resolved.updated_at, resolved.case_id]);
      return resolved;
    });
  }

  async findCase(id: string): Promise<DirectorCase | null> {
    const row = await queryOne<DirectorCaseRow>(this.db, `
      SELECT id, title, goal, project, session_id, team_id, created_at, updated_at FROM director_cases WHERE id = ?
    `, [id]);
    return row ?? null;
  }

  /**
   * 目標面に出している状態カードの所在。 更新するために覚えておく
   * (毎回新規投稿すると同じ内容で面が埋まる)。
   */
  async findStatusCard(caseId: string): Promise<{ channelId: string; messageId: string } | null> {
    const row = await queryOne<{ channelId: string | null; messageId: string | null }>(this.db, `
      SELECT status_card_channel_id AS "channelId", status_card_message_id AS "messageId"
        FROM director_cases WHERE id = ?
    `, [caseId]);
    if (!row?.channelId || !row.messageId) return null;
    return { channelId: row.channelId, messageId: row.messageId };
  }

  /** null を渡すと所在を忘れる (カードが消えていた場合、 次は新規投稿になる)。 */
  async rememberStatusCard(caseId: string, card: { channelId: string; messageId: string } | null): Promise<void> {
    await this.db.exec(`
      UPDATE director_cases SET status_card_channel_id = ?, status_card_message_id = ? WHERE id = ?
    `, [card?.channelId ?? null, card?.messageId ?? null, caseId]);
  }

  /** kanban / 一覧用。 team 指定で絞り、 未指定なら全件を更新順で返す。 */
  async listCases(filter: { teamId?: string; limit?: number } = {}): Promise<DirectorCase[]> {
    const limit = Math.min(Math.max(filter.limit ?? 200, 1), 500);
    if (filter.teamId) {
      return await this.db.query<DirectorCaseRow>(`
        SELECT id, title, goal, project, session_id, team_id, created_at, updated_at
        FROM director_cases WHERE team_id = ? ORDER BY updated_at DESC LIMIT ?
      `, [filter.teamId, limit]);
    }
    return await this.db.query<DirectorCaseRow>(`
      SELECT id, title, goal, project, session_id, team_id, created_at, updated_at
      FROM director_cases ORDER BY updated_at DESC LIMIT ?
    `, [limit]);
  }

  /**
   * kanban 用 read model。case と step を件数に依存しない 2 クエリで取得する。
   * @implements spec/feature/director-goal-flow.md 受け入れ基準 4
   */
  async listCasesWithSteps(
    filter: { teamId?: string; limit?: number } = {},
  ): Promise<Array<{ case: DirectorCase; steps: DirectorStepSummary[] }>> {
    const cases = await this.listCases(filter);
    if (cases.length === 0) return [];
    const placeholders = cases.map(() => "?").join(", ");
    const steps = await this.db.query<DirectorStepSummaryRow>(`
      SELECT s.id, s.case_id, s.sequence, s.kind, s.title, s.status,
             CASE
               WHEN s.status != 'blocked' THEN NULL
               WHEN s.delegation_run_id IS NOT NULL
                AND s.handoff_note = 'delegation run ' || s.delegation_run_id || ' not found'
                 THEN 'run-missing'
               WHEN s.delegation_run_id IS NOT NULL
                AND s.handoff_note IN (
                  'delegation run ' || s.delegation_run_id || ' failed',
                  'delegation run ' || s.delegation_run_id || ' spawn_failed'
                )
                 THEN 'run-failed'
               WHEN EXISTS (
                 SELECT 1 FROM director_decisions d
                  WHERE d.step_id = s.id
                    AND d.decision = 'ask_human'
                    AND d.plan_version IS NULL
                    AND d.human_answered_at IS NULL
               ) THEN 'human-decision'
               WHEN s.handoff_note IS NOT NULL THEN 'internal-note'
               ELSE 'not-recorded'
             END AS blocked_reason
        FROM director_steps s
       WHERE s.case_id IN (${placeholders})
       ORDER BY s.case_id, s.sequence ASC
    `, [...cases.map((row) => row.id)]);
    const stepsByCase = new Map<string, DirectorStepSummary[]>();
    for (const step of steps) {
      const grouped = stepsByCase.get(step.case_id) ?? [];
      grouped.push({
        id: step.id,
        sequence: step.sequence,
        kind: step.kind,
        title: step.title,
        status: step.status,
        blocked_reason: step.blocked_reason,
      });
      stepsByCase.set(step.case_id, grouped);
    }
    return cases.map((row) => ({ case: row, steps: stepsByCase.get(row.id) ?? [] }));
  }

  /**
   * 課題スカウト向け。既存 case / step を更新せずに観測 signal だけを集約する。
   * @implements spec/feature/director-issue-scout.md §1
   */
  async issueSignals(input: {
    teamId: string;
    days: number;
    now: number;
    maxRunsPerCase: number;
  }): Promise<DirectorIssueSignalRows> {
    const caseCount = (await queryOne<{ count: number }>(this.db, "SELECT COUNT(*) AS count FROM director_cases WHERE team_id = ?", [input.teamId]))!.count;
    const blockedSteps = await this.db.query<DirectorIssueSignals["blocked_steps"][number]>(`
      SELECT c.id AS case_id, c.title AS case_title, s.id AS step_id, s.title AS step_title,
             CASE
               WHEN s.delegation_run_id IS NOT NULL
                AND s.handoff_note = 'delegation run ' || s.delegation_run_id || ' not found'
                 THEN 'run-missing'
               WHEN s.delegation_run_id IS NOT NULL
                AND s.handoff_note IN (
                  'delegation run ' || s.delegation_run_id || ' failed',
                  'delegation run ' || s.delegation_run_id || ' spawn_failed'
                )
                 THEN 'run-failed'
               ELSE NULL
             END AS note,
             s.updated_at
        FROM director_cases c JOIN director_steps s ON s.case_id = c.id
       WHERE c.team_id = ? AND s.status = 'blocked'
       ORDER BY s.updated_at DESC
    `, [input.teamId]);
    const staleBefore = input.now - input.days * 86_400_000 / 2;
    const stalledCases = await this.db.query<DirectorIssueSignals["stalled_cases"][number]>(`
      SELECT c.id AS case_id, c.title, c.updated_at
        FROM director_cases c
       WHERE c.team_id = ? AND c.updated_at < ?
         AND EXISTS (
           SELECT 1 FROM director_steps s
            WHERE s.case_id = c.id AND s.status NOT IN ('completed', 'cancelled')
         )
       ORDER BY c.updated_at ASC
    `, [input.teamId, staleBefore]);
    const exhaustedCases = await this.db.query<DirectorIssueSignals["budget_exhausted_cases"][number]>(`
      SELECT c.id AS case_id, c.title, COUNT(s.id) AS launched
        FROM director_cases c JOIN director_steps s ON s.case_id = c.id
       WHERE c.team_id = ? AND s.delegation_run_id IS NOT NULL
       GROUP BY c.id, c.title
      HAVING COUNT(s.id) >= ?
       ORDER BY launched DESC, c.updated_at ASC
    `, [input.teamId, input.maxRunsPerCase]);
    return {
      blocked_steps: blockedSteps,
      stalled_cases: stalledCases,
      budget_exhausted_cases: exhaustedCases,
      case_count: caseCount,
    };
  }

  async findLatestCaseForSession(sessionId: string): Promise<DirectorCase | null> {
    return (await queryOne<DirectorCaseRow>(this.db, `
      SELECT id, title, goal, project, session_id, team_id, created_at, updated_at
      FROM director_cases WHERE session_id = ? ORDER BY updated_at DESC LIMIT 1
    `, [sessionId])) ?? null;
  }

  async findCaseDetail(id: string): Promise<DirectorCaseDetail | null> {
    const found = await this.findCase(id);
    if (!found) return null;
    return {
      case: found,
      steps: await this.listSteps(id),
      decisions: await this.listDecisions(id),
    };
  }

  async findStep(id: string): Promise<DirectorStep | null> {
    const row = await queryOne<DirectorStepRow>(this.db, `
      SELECT id, case_id, sequence, kind, title, status, task_path, delegation_run_id,
             local_pr_id, confirm_run_id, handoff_note, created_at, updated_at
        FROM director_steps WHERE id = ?
    `, [id]);
    return row ?? null;
  }

  async listSteps(caseId: string): Promise<DirectorStep[]> {
    return await this.db.query<DirectorStepRow>(`
      SELECT id, case_id, sequence, kind, title, status, task_path, delegation_run_id,
             local_pr_id, confirm_run_id, handoff_note, created_at, updated_at
        FROM director_steps WHERE case_id = ? ORDER BY sequence ASC
    `, [caseId]);
  }

  async updateStepStatus(input: {
    id: string;
    status: DirectorStepStatus;
    handoff_note: string | null | undefined;
    updated_at: number;
    /** 巡回など read→write 経路の競合防止。未指定なら従来どおり無条件更新。 */
    expected_status?: DirectorStepStatus;
    plan_answer?: { decisionId: string; answer: string };
  }): Promise<DirectorStep | null> {
    return await inWriteTransaction(this.db, async (tx) => {
      const repo = new DirectorRepo(tx);
      const existing = await repo.findStep(input.id);
      if (!existing) return null;
      const note = input.handoff_note === undefined ? existing.handoff_note : input.handoff_note;
      const updated = input.expected_status === undefined
        ? (await tx.exec(`
            UPDATE director_steps SET status = ?, handoff_note = ?, updated_at = ? WHERE id = ?
          `, [input.status, note, input.updated_at, input.id]))
        : (await tx.exec(`
            UPDATE director_steps SET status = ?, handoff_note = ?, updated_at = ?
             WHERE id = ? AND status = ?
          `, [input.status, note, input.updated_at, input.id, input.expected_status]));
      if (updated.changes !== 1) return null;
      if (input.plan_answer) {
        const answered = await tx.exec(`UPDATE director_decisions SET human_answer = ?, human_answered_at = ?
          WHERE id = ? AND step_id = ? AND plan_version IS NOT NULL AND human_answered_at IS NULL`, [input.plan_answer.answer, input.updated_at, input.plan_answer.decisionId, input.id]);
        if (answered.changes !== 1) throw new Error("Plan answer changed before persistence");
      }
      await tx.exec(`UPDATE director_cases SET updated_at = ${dialectOf(tx).greater("updated_at", "?")} WHERE id = ?`, [input.updated_at, existing.case_id]);
      return { ...existing, status: input.status, handoff_note: note, updated_at: input.updated_at };
    });
  }

  /**
   * 巡回起動の記録: step へ委託 run の参照を焼き、active にする
   * (spec/feature/director-patrol.md §1.2)。run の状態は複製しない。
   */
  async assignStepRun(input: {
    id: string;
    delegation_run_id: string;
    updated_at: number;
    expected_status: "pending";
  }): Promise<DirectorStep | null> {
    return await inWriteTransaction(this.db, async (tx) => {
      const repo = new DirectorRepo(tx);
      const existing = await repo.findStep(input.id);
      if (!existing) return null;
      const updated = await tx.exec(`
        UPDATE director_steps SET delegation_run_id = ?, status = 'active', updated_at = ?
         WHERE id = ? AND status = ? AND delegation_run_id IS NULL
      `, [input.delegation_run_id, input.updated_at, input.id, input.expected_status]);
      if (updated.changes !== 1) return null;
      await tx.exec(`UPDATE director_cases SET updated_at = ${dialectOf(tx).greater("updated_at", "?")} WHERE id = ?`, [input.updated_at, existing.case_id]);
      return {
        ...existing,
        delegation_run_id: input.delegation_run_id,
        status: "active" as const,
        updated_at: input.updated_at,
      };
    });
  }

  async createDecision(input: DirectorDecisionRecord): Promise<DirectorDecisionRecord> {
    // Genius は外部サービス境界なので、既知フィールドだけを監査保存・API 応答へ通す。
    // 構文上は JSON 化できても契約外の内部フィールドをそのまま永続化しない。
    const geniusCards = readCards(JSON.stringify(input.genius_cards));
    await inWriteTransaction(this.db, async (tx) => {
      await tx.exec(`
        INSERT INTO director_decisions(
          id, case_id, step_id, kind, question, facts_json, options_json, impact, decision,
          instruction, genius_available, genius_cards_json, created_at, plan_version, plan_md_ref
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
      `, [input.id, input.case_id, input.step_id, input.kind, input.question,
        JSON.stringify(input.facts), JSON.stringify(input.options), input.impact, input.decision,
        input.instruction, input.genius_available ? 1 : 0, JSON.stringify(geniusCards), input.created_at, input.plan_version ?? null, input.plan_md_ref ?? null]);
      // 判断の追加も case の監査履歴を変更する。step 遷移を伴わない proceed / self_judge
      // でも read model の更新時刻が進むよう、同じ transaction で case を touch する。
      await tx.exec(`UPDATE director_cases SET updated_at = ${dialectOf(tx).greater("updated_at", "?")} WHERE id = ?`, [input.created_at, input.case_id]);
    });
    return { ...input, genius_cards: geniusCards };
  }

  async listDecisions(caseId: string): Promise<DirectorDecisionRecord[]> {
    const rows = await this.db.query<DirectorDecisionRow>(`
      SELECT ${DECISION_COLUMNS}
        FROM director_decisions WHERE case_id = ? ORDER BY audit_sequence ASC
    `, [caseId]);
    return rows.map(toDecisionRecord);
  }

  /** ask_human 束ねカード投稿後、載せた decision へカード id を刻む (回答マッピングの正本)。 */
  assignPendingQuestion(decisionIds: readonly string[], pendingQuestionId: number): Promise<void> {
    return inWriteTransaction(this.db, async (tx) => {
      for (const id of decisionIds) {
        await tx.exec("UPDATE director_decisions SET pending_question_id = ? WHERE id = ?", [pendingQuestionId, id]);
      }
    });
  }

  /** 設問カード 1 枚に束ねられた decision 群を投稿時と同じ順序 (audit_sequence) で返す。 */
  async listDecisionsByPendingQuestion(pendingQuestionId: number): Promise<DirectorDecisionRecord[]> {
    const rows = await this.db.query<DirectorDecisionRow>(`
      SELECT ${DECISION_COLUMNS}
        FROM director_decisions WHERE pending_question_id = ? ORDER BY audit_sequence ASC
    `, [pendingQuestionId]);
    return rows.map(toDecisionRecord);
  }

  /** 停止や flush 失敗の後に回収する、未投稿の Decision Request 由来 ask_human。 */
  async listUnpostedAskHumanDecisions(): Promise<DirectorDecisionRecord[]> {
    const rows = await this.db.query<DirectorDecisionRow>(`
      SELECT ${DECISION_COLUMNS}
        FROM director_decisions
       WHERE decision = 'ask_human'
         AND plan_version IS NULL
         AND pending_question_id IS NULL
         AND human_answered_at IS NULL
       ORDER BY audit_sequence ASC
    `);
    return rows.map(toDecisionRecord);
  }

  /** question は回答済みだが decision 反映前に停止した場合の再適用候補。 */
  async listPendingQuestionIdsAwaitingAnswerApplication(): Promise<number[]> {
    const rows = await this.db.query<{ pending_question_id: number }>(`
      SELECT DISTINCT pending_question_id
        FROM director_decisions
       WHERE decision = 'ask_human'
         AND plan_version IS NULL
         AND pending_question_id IS NOT NULL
         AND human_answered_at IS NULL
       ORDER BY pending_question_id ASC
    `);
    return rows.map((row) => row.pending_question_id);
  }

  /** plan 提出分を除き、step に未回答の人間判断が残っているか。 */
  async hasUnansweredAskHumanDecisions(stepId: string): Promise<boolean> {
    const row = await queryOne(this.db, `
      SELECT 1
        FROM director_decisions
       WHERE step_id = ?
         AND decision = 'ask_human'
         AND plan_version IS NULL
         AND human_answered_at IS NULL
       LIMIT 1
    `, [stepId]);
    return row !== null;
  }

  /** 人間の回答を監査保存する。既回答は上書きしない (最初の回答が正)。 */
  async recordHumanAnswer(decisionId: string, answer: string, answeredAt: number): Promise<boolean> {
    const info = await this.db.exec(`
      UPDATE director_decisions SET human_answer = ?, human_answered_at = ?
       WHERE id = ? AND human_answered_at IS NULL
    `, [answer, answeredAt, decisionId]);
    return info.changes > 0;
  }

  /**
   * case 単位で未回答の ask_human decision が残っているか。
   *
   * 問診の起動ガード (spec/feature/director-inquiry-session.md §4) に使う。step 単位の
   * {@link hasUnansweredAskHumanDecisions} と違い、停滞のように step を特定できない
   * 事由でも判定できる必要があるため case で引く。
   */
  async hasUnansweredAskHumanDecisionsForCase(caseId: string): Promise<boolean> {
    const row = await queryOne(this.db, `
      SELECT 1
        FROM director_decisions
       WHERE case_id = ?
         AND decision = 'ask_human'
         AND plan_version IS NULL
         AND human_answered_at IS NULL
       LIMIT 1
    `, [caseId]);
    return row !== null;
  }

  /** 連続停滞 tick 数。未知の case は 0 (停滞していない扱い)。 */
  async getStallTicks(caseId: string): Promise<number> {
    const row = await queryOne<{ stall_ticks: number }>(this.db, "SELECT stall_ticks FROM director_cases WHERE id = ?", [caseId]);
    return row?.stall_ticks ?? 0;
  }

  /**
   * 連続停滞 tick 数を書く。
   *
   * `updated_at` は触らない。これは巡回の内部カウンタであって case の前進ではなく、
   * 更新すると listCases の並び (updated_at DESC) が「動いている case」に見えてしまう。
   */
  async setStallTicks(caseId: string, ticks: number): Promise<void> {
    await this.db.exec("UPDATE director_cases SET stall_ticks = ? WHERE id = ?", [Math.max(0, Math.trunc(ticks)), caseId]);
  }
}

const DECISION_COLUMNS = `id, case_id, step_id, kind, question, facts_json, options_json, impact, decision,
             instruction, genius_available, genius_cards_json, created_at, plan_version, plan_md_ref,
             pending_question_id, human_answer, human_answered_at`;

function toDecisionRecord(row: DirectorDecisionRow): DirectorDecisionRecord {
  return {
    id: row.id,
    case_id: row.case_id,
    step_id: row.step_id,
    kind: row.kind,
    question: row.question,
    facts: readStringArray(row.facts_json),
    options: readStringArray(row.options_json),
    impact: row.impact,
    decision: row.decision,
    instruction: row.instruction,
    genius_available: row.genius_available === 1,
    genius_cards: readCards(row.genius_cards_json),
    created_at: row.created_at,
    plan_version: row.plan_version,
    plan_md_ref: row.plan_md_ref,
    pending_question_id: row.pending_question_id,
    human_answer: row.human_answer,
    human_answered_at: row.human_answered_at,
  };
}

function readStringArray(value: string): string[] {
  try {
    const parsed = JSON.parse(value) as unknown;
    return Array.isArray(parsed) ? parsed.filter((item): item is string => typeof item === "string") : [];
  } catch {
    return [];
  }
}

function readCards(value: string): DirectorDecisionRecord["genius_cards"] {
  try {
    const parsed = JSON.parse(value) as unknown;
    if (!Array.isArray(parsed)) return [];
    const cards: GeniusCard[] = [];
    for (const value of parsed) {
      const card = readCard(value);
      if (!card) return [];
      cards.push(card);
    }
    return cards;
  } catch {
    return [];
  }
}

function readCard(value: unknown): GeniusCard | null {
  if (!value || typeof value !== "object") return null;
  const row = value as Record<string, unknown>;
  if (
    typeof row.id !== "string"
    || row.id.trim().length === 0
    || typeof row.title !== "string"
    || row.title.trim().length === 0
    || typeof row.score !== "number"
    || !Number.isFinite(row.score)
  ) {
    return null;
  }
  for (const key of ["domain", "situation", "judgment", "rationale"] as const) {
    if (row[key] !== undefined && typeof row[key] !== "string") return null;
  }
  if (row.category !== undefined && row.category !== null && typeof row.category !== "string") {
    return null;
  }
  if (row.confidence !== undefined && (typeof row.confidence !== "number" || !Number.isFinite(row.confidence))) {
    return null;
  }
  if (row.tags !== undefined && (!Array.isArray(row.tags) || !row.tags.every((tag) => typeof tag === "string"))) {
    return null;
  }
  const card: GeniusCard = {
    id: row.id,
    title: row.title,
    score: row.score,
  };
  if (typeof row.domain === "string") card.domain = row.domain;
  if (typeof row.category === "string" || row.category === null) card.category = row.category;
  if (typeof row.situation === "string") card.situation = row.situation;
  if (typeof row.judgment === "string") card.judgment = row.judgment;
  if (typeof row.rationale === "string") card.rationale = row.rationale;
  if (typeof row.confidence === "number") card.confidence = row.confidence;
  if (Array.isArray(row.tags)) card.tags = row.tags as string[];
  return card;
}
