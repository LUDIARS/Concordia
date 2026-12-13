import { inWriteTransaction, queryOne } from "../db/port/db-port.js";
import type { DbQueryable } from "../db/port/types.js";
import {
  ACTIVE_STATES,
  OPEN_STATES,
  type Decision,
  type ManagementEvent,
  type ManagementRequest,
  type Mission,
  type RequestState,
} from "./domain.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:7fb4ad5a */
import augurContract_510efa87 from './source-receipts.contract.js'; /* augur-inject:contract-predicate:6508db4e */

/**
 * CDGD マネジメント層の永続化。 表は migration 120 (management-sidecar) が作る。
 * 依頼の遷移は revision の CAS、 冪等キーは UNIQUE 制約で守る (CC-MGMT-INV-02)。
 */

type Row = Record<string, unknown>;

interface ManagementSourceStatus {
  source: string;
  last_observed_at: number;
  last_received_at: number;
  last_seq: number;
}

function json<T>(value: unknown, fallback: T): T {
  if (typeof value !== "string") return fallback;
  try {
    return JSON.parse(value) as T;
  } catch {
    return fallback;
  }
}

function toMission(row: Row): Mission {
  return {
    id: row.id as string,
    name: row.name as string,
    department_id: (row.department_id as string | null) ?? null,
    project_codes: json<string[]>(row.project_codes, []),
    goal: row.goal as string,
    allowed_kinds: json<string[]>(row.allowed_kinds, []),
    human_gate_kinds: json<string[]>(row.human_gate_kinds, []),
    requires_effect_check: row.requires_effect_check === 1,
    allow_ai_only_evidence: row.allow_ai_only_evidence === 1,
    autonomous_evaluation: row.autonomous_evaluation === 1,
    max_open_requests: row.max_open_requests as number,
    daily_request_limit: row.daily_request_limit as number,
    review_interval_minutes: row.review_interval_minutes as number,
    status: row.status as Mission["status"],
    token_hash: row.token_hash as string,
    created_at: row.created_at as number,
    updated_at: row.updated_at as number,
    revision: row.revision as number,
  };
}

function toRequest(row: Row): ManagementRequest {
  return {
    id: row.id as string,
    mission_id: row.mission_id as string,
    request_key: row.request_key as string,
    kind: row.kind as string,
    project_code: row.project_code as string,
    target_key: row.target_key as string,
    purpose: row.purpose as string,
    completion_criteria: row.completion_criteria as string,
    evidence_seqs: json<number[]>(row.evidence_seqs, []),
    rationale: row.rationale as string,
    state: row.state as RequestState,
    attached_to: (row.attached_to as string | null) ?? null,
    session_id: (row.session_id as string | null) ?? null,
    spawn_id: (row.spawn_id as string | null) ?? null,
    launch_deadline_at: (row.launch_deadline_at as number | null) ?? null,
    outcome_summary: (row.outcome_summary as string | null) ?? null,
    outcome_refs: json<string[]>(row.outcome_refs, []),
    human_note: (row.human_note as string | null) ?? null,
    error: (row.error as string | null) ?? null,
    created_at: row.created_at as number,
    updated_at: row.updated_at as number,
    revision: row.revision as number,
    delivered_revision: (row.delivered_revision as number | undefined) ?? 0,
    discord_message_id: (row.discord_message_id as string | null | undefined) ?? null,
  };
}

function toDecision(row: Row): Decision {
  return {
    id: row.id as string,
    mission_id: row.mission_id as string,
    decision_key: row.decision_key as string,
    verdict: row.verdict as Decision["verdict"],
    evidence_seqs: json<number[]>(row.evidence_seqs, []),
    rationale: row.rationale as string,
    request_id: (row.request_id as string | null) ?? null,
    created_at: row.created_at as number,
  };
}

const placeholders = (n: number): string => Array.from({ length: n }, () => "?").join(",");

export interface MissionWrite {
  name: string;
  department_id: string | null;
  project_codes: string[];
  goal: string;
  allowed_kinds: string[];
  human_gate_kinds: string[];
  requires_effect_check: boolean;
  allow_ai_only_evidence: boolean;
  autonomous_evaluation: boolean;
  max_open_requests: number;
  daily_request_limit: number;
  review_interval_minutes: number;
}

export interface RequestPatch {
  state?: RequestState;
  session_id?: string | null;
  spawn_id?: string | null;
  launch_deadline_at?: number | null;
  outcome_summary?: string | null;
  outcome_refs?: string[];
  human_note?: string | null;
  error?: string | null;
}

export class ManagementRepository {
  /** db: 口そのもの、 または呼ぶ側のトランザクション。 */
  constructor(private readonly db: DbQueryable) {}

  /** 書き込みのトランザクション。 すでにトランザクションの中ならその中で走る。 */
  transaction<T>(run: (repo: ManagementRepository, tx: DbQueryable) => Promise<T>): Promise<T> {
    return inWriteTransaction(this.db, (tx) => run(tx === this.db ? this : new ManagementRepository(tx), tx));
  }

  // ── missions ───────────────────────────────────────────────

  async insertMission(id: string, input: MissionWrite, tokenHash: string, now: number): Promise<Mission> {
    await this.db.exec(`INSERT INTO management_missions (
      id, name, department_id, project_codes, goal, allowed_kinds, human_gate_kinds, requires_effect_check,
      allow_ai_only_evidence, autonomous_evaluation,
      max_open_requests, daily_request_limit, review_interval_minutes, status, token_hash,
      acknowledged_seq, created_at, updated_at, revision
    ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 'active', ?, 0, ?, ?, 1)`, [
      id, input.name, input.department_id, JSON.stringify(input.project_codes), input.goal,
      JSON.stringify(input.allowed_kinds), JSON.stringify(input.human_gate_kinds), input.requires_effect_check ? 1 : 0,
      input.allow_ai_only_evidence ? 1 : 0, input.autonomous_evaluation ? 1 : 0,
      input.max_open_requests, input.daily_request_limit, input.review_interval_minutes, tokenHash, now, now,
    ]);
    return (await this.findMission(id))!;
  }

  async updateMission(id: string, input: MissionWrite, now: number): Promise<Mission | null> {
    await this.db.exec(`UPDATE management_missions SET name=?, department_id=?, project_codes=?, goal=?,
      allowed_kinds=?, human_gate_kinds=?, requires_effect_check=?, max_open_requests=?, daily_request_limit=?,
      allow_ai_only_evidence=?, autonomous_evaluation=?, review_interval_minutes=?, updated_at=?, revision=revision+1 WHERE id=?`, [
      input.name, input.department_id, JSON.stringify(input.project_codes), input.goal,
      JSON.stringify(input.allowed_kinds), JSON.stringify(input.human_gate_kinds), input.requires_effect_check ? 1 : 0,
      input.max_open_requests, input.daily_request_limit, input.allow_ai_only_evidence ? 1 : 0,
      input.autonomous_evaluation ? 1 : 0, input.review_interval_minutes, now, id,
    ]);
    return this.findMission(id);
  }

  async setMissionStatus(id: string, status: Mission["status"], now: number): Promise<Mission | null> {
    await this.db.exec("UPDATE management_missions SET status=?, updated_at=?, revision=revision+1 WHERE id=?", [status, now, id]);
    return this.findMission(id);
  }

  async setMissionToken(id: string, tokenHash: string, now: number): Promise<Mission | null> {
    await this.db.exec("UPDATE management_missions SET token_hash=?, updated_at=?, revision=revision+1 WHERE id=?", [tokenHash, now, id]);
    return this.findMission(id);
  }

  async findMission(id: string): Promise<Mission | null> {
    const row = await queryOne<Row>(this.db, "SELECT * FROM management_missions WHERE id = ?", [id]);
    return row ? toMission(row) : null;
  }

  async findMissionByTokenHash(hash: string): Promise<Mission | null> {
    const row = await queryOne<Row>(this.db, "SELECT * FROM management_missions WHERE token_hash = ?", [hash]);
    return row ? toMission(row) : null;
  }

  async listMissions(): Promise<Mission[]> {
    return (await this.db.query<Row>("SELECT * FROM management_missions ORDER BY created_at DESC")).map(toMission);
  }

  async acknowledgedSeq(missionId: string): Promise<number> {
    const row = await queryOne<{ acknowledged_seq: number }>(this.db,
      "SELECT acknowledged_seq FROM management_missions WHERE id = ?", [missionId]);
    return row?.acknowledged_seq ?? 0;
  }

  /** 前進だけを許す。 戻す更新は無視する。 */
  async advanceAcknowledged(missionId: string, seq: number, now: number): Promise<number> {
    await this.db.exec(`UPDATE management_missions SET acknowledged_seq=?, updated_at=?
      WHERE id=? AND acknowledged_seq < ?`, [seq, now, missionId, seq]);
    return this.acknowledgedSeq(missionId);
  }

  // ── events ─────────────────────────────────────────────────

  async findEventByKey(key: string): Promise<ManagementEvent | null> {
    return queryOne<ManagementEvent>(this.db, "SELECT * FROM management_events WHERE event_key = ?", [key]);
  }

  async insertEvent(event: Omit<ManagementEvent, "seq">): Promise<ManagementEvent> {
    const row = await queryOne<{ seq: number }>(this.db, `INSERT INTO management_events (
      event_key, source, kind, project_code, target_key, origin, parent_request_id, summary, ref_url, observed_at, created_at
    ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) RETURNING seq`, [
      event.event_key, event.source, event.kind, event.project_code, event.target_key, event.origin,
      event.parent_request_id, event.summary, event.ref_url, event.observed_at, event.created_at,
    ]);
    if (!row) throw new Error("management event insert returned no row");
    return { ...event, seq: Number(row.seq) };
  }

  async eventsForProjects(projects: readonly string[], afterSeq: number, limit: number): Promise<ManagementEvent[]> {
    if (projects.length === 0) return [];
    return this.db.query<ManagementEvent>(`SELECT * FROM management_events WHERE project_code IN (${placeholders(projects.length)})
      AND seq > ? ORDER BY seq ASC LIMIT ?`, [...projects, afterSeq, limit]);
  }

  /**
   * 出所と kind ごとの最後に保存したイベント (seq が最大の行)。 Gen5 の流れの状態が読む
   * (spec/feature/gen5-flow-status.md CC-GEN5-STATUS-01)。
   */
  async latestEventsBySourceKind(projects: readonly string[]): Promise<ManagementEvent[]> {
    if (projects.length === 0) return [];
    return this.db.query<ManagementEvent>(`SELECT e.* FROM management_events e JOIN (
        SELECT MAX(seq) AS seq FROM management_events WHERE project_code IN (${placeholders(projects.length)})
        GROUP BY source, kind
      ) latest ON e.seq = latest.seq ORDER BY e.seq`, [...projects]);
  }

  /**
   * あるプロジェクトの、 ある出所と kind の最後の 1 件 (seq が最大)。 Gen5 の段階と周回の判定が読む
   * (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-02)。
   */
  async latestEventOfKind(project: string, source: string, kind: string): Promise<ManagementEvent | null> {
    return queryOne<ManagementEvent>(this.db, `SELECT * FROM management_events
      WHERE project_code = ? AND source = ? AND kind = ? ORDER BY seq DESC LIMIT 1`, [project, source, kind]);
  }

  /** 変更列に保存されている project_code の一覧 (送信元が登録コードと別の綴りで送った行を見つけるため)。 */
  async eventProjectCodes(): Promise<string[]> {
    return (await this.db.query<{ project_code: string }>(
      "SELECT DISTINCT project_code FROM management_events ORDER BY project_code")).map((r) => r.project_code);
  }

  async eventsBySeq(projects: readonly string[], seqs: readonly number[]): Promise<ManagementEvent[]> {
    if (projects.length === 0 || seqs.length === 0) return [];
    return this.db.query<ManagementEvent>(`SELECT * FROM management_events WHERE project_code IN (${placeholders(projects.length)})
      AND seq IN (${placeholders(seqs.length)}) ORDER BY seq`, [...projects, ...seqs]);
  }

  /**
   * 判断が必要な seq。 Cc 自身の記録 (origin=system) は依頼の経過報告なので判断を求めない。
   */
  async pendingSeqs(projects: readonly string[], afterSeq: number, uptoSeq: number): Promise<number[]> {
    if (projects.length === 0) return [];
    return (await this.db.query<{ seq: number }>(`SELECT seq FROM management_events WHERE project_code IN (${placeholders(projects.length)})
      AND seq > ? AND seq <= ? AND origin <> 'system' ORDER BY seq`, [...projects, afterSeq, uptoSeq]))
      .map((r) => r.seq);
  }

  async countPending(projects: readonly string[], afterSeq: number): Promise<number> {
    if (projects.length === 0) return 0;
    const row = await queryOne<{ n: number }>(this.db, `SELECT COUNT(*) AS n FROM management_events WHERE project_code IN (${placeholders(projects.length)})
      AND seq > ?`, [...projects, afterSeq]);
    return row?.n ?? 0;
  }

  async sourceLastSeen(projects: readonly string[]): Promise<ManagementSourceStatus[]> {
    if (projects.length === 0) return [];
    return this.db.query<ManagementSourceStatus>(`SELECT source, MAX(observed_at) AS last_observed_at,
        MAX(created_at) AS last_received_at, MAX(seq) AS last_seq
      FROM management_events WHERE project_code IN (${placeholders(projects.length)}) GROUP BY source ORDER BY source`, [...projects]);
  }

  // ── decisions ──────────────────────────────────────────────

  async findDecision(missionId: string, key: string): Promise<Decision | null> {
    const row = await queryOne<Row>(this.db, "SELECT * FROM management_decisions WHERE mission_id = ? AND decision_key = ?", [missionId, key]);
    return row ? toDecision(row) : null;
  }

  async insertDecision(decision: Decision): Promise<Decision> {
    await this.db.exec(`INSERT INTO management_decisions (id, mission_id, decision_key, verdict, evidence_seqs, rationale, request_id, created_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?)`, [
      decision.id, decision.mission_id, decision.decision_key, decision.verdict,
      JSON.stringify(decision.evidence_seqs), decision.rationale, decision.request_id, decision.created_at,
    ]);
    return decision;
  }

  async recentDecisions(missionId: string, limit: number): Promise<Decision[]> {
    return (await this.db.query<Row>("SELECT * FROM management_decisions WHERE mission_id = ? ORDER BY created_at DESC, id DESC LIMIT ?",
      [missionId, limit])).map(toDecision);
  }

  /** 判断の根拠に含まれた seq 集合 (依頼は自動で判断を残すので判断表だけを見る)。 */
  async coveredSeqs(missionId: string, afterSeq: number): Promise<Set<number>> {
    const covered = new Set<number>();
    const rows = await this.db.query<{ evidence_seqs: string }>("SELECT evidence_seqs FROM management_decisions WHERE mission_id = ?", [missionId]);
    for (const row of rows) {
      for (const seq of json<number[]>(row.evidence_seqs, [])) if (seq > afterSeq) covered.add(seq);
    }
    return covered;
  }

  // ── requests ───────────────────────────────────────────────

  async findRequest(id: string): Promise<ManagementRequest | null> {
    const row = await queryOne<Row>(this.db, "SELECT * FROM management_requests WHERE id = ?", [id]);
    return row ? toRequest(row) : null;
  }

  async findRequestByKey(missionId: string, key: string): Promise<ManagementRequest | null> {
    const row = await queryOne<Row>(this.db, "SELECT * FROM management_requests WHERE mission_id = ? AND request_key = ?", [missionId, key]);
    return row ? toRequest(row) : null;
  }

  /** 同じ対象・種別の未完了依頼 (任務をまたいで照合する)。 */
  async findOpenForTarget(project: string, targetKey: string, kind: string): Promise<ManagementRequest | null> {
    const row = await queryOne<Row>(this.db, `SELECT * FROM management_requests WHERE project_code = ? AND target_key = ? AND kind = ?
      AND state IN (${placeholders(OPEN_STATES.length)}) ORDER BY created_at ASC LIMIT 1`, [project, targetKey, kind, ...OPEN_STATES]);
    return row ? toRequest(row) : null;
  }

  async countActive(missionId: string): Promise<number> {
    const row = await queryOne<{ n: number }>(this.db, `SELECT COUNT(*) AS n FROM management_requests WHERE mission_id = ?
      AND state IN (${placeholders(ACTIVE_STATES.length)})`, [missionId, ...ACTIVE_STATES]);
    return row?.n ?? 0;
  }

  async countSince(missionId: string, since: number): Promise<number> {
    const row = await queryOne<{ n: number }>(this.db, `SELECT COUNT(*) AS n FROM management_requests WHERE mission_id = ? AND created_at >= ?
      AND state NOT IN ('attached', 'rejected')`, [missionId, since]);
    return row?.n ?? 0;
  }

  async countRunning(): Promise<number> {
    const row = await queryOne<{ count: number }>(this.db, `SELECT COUNT(*) AS count FROM management_requests AS request
      LEFT JOIN sessions AS session ON session.id = request.session_id
      WHERE request.state IN ('launching', 'launch_unknown')
        OR (request.state != 'attached' AND session.status IN ('active', 'blocked'))
        OR (request.state = 'dispatched' AND session.id IS NULL)`);
    return row?.count ?? 0;
  }

  async insertRequest(request: ManagementRequest): Promise<ManagementRequest> {
    await this.db.exec(`INSERT INTO management_requests (
      id, mission_id, request_key, kind, project_code, target_key, purpose, completion_criteria, evidence_seqs, rationale,
      state, attached_to, session_id, spawn_id, launch_deadline_at, outcome_summary, outcome_refs, human_note, error,
      created_at, updated_at, revision
    ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`, [
      request.id, request.mission_id, request.request_key, request.kind, request.project_code, request.target_key,
      request.purpose, request.completion_criteria, JSON.stringify(request.evidence_seqs), request.rationale,
      request.state, request.attached_to, request.session_id, request.spawn_id, request.launch_deadline_at,
      request.outcome_summary, JSON.stringify(request.outcome_refs), request.human_note, request.error,
      request.created_at, request.updated_at, request.revision,
    ]);
    return request;
  }

  /** CAS 遷移。 他者が先に更新していたら null。 */
  async transition(row: ManagementRequest, patch: RequestPatch, now: number): Promise<ManagementRequest | null> {
    const next: ManagementRequest = { ...row, ...patch, updated_at: now, revision: row.revision + 1 };
    const info = await this.db.exec(`UPDATE management_requests SET state=?, session_id=?, spawn_id=?, launch_deadline_at=?,
      outcome_summary=?, outcome_refs=?, human_note=?, error=?, updated_at=?, revision=?
      WHERE id=? AND revision=?`, [
      next.state, next.session_id, next.spawn_id, next.launch_deadline_at, next.outcome_summary,
      JSON.stringify(next.outcome_refs), next.human_note, next.error, now, next.revision, row.id, row.revision,
    ]);
    return info.changes === 1 ? next : null;
  }

  async listRequestsByStates(states: readonly RequestState[], limit: number): Promise<ManagementRequest[]> {
    return (await this.db.query<Row>(`SELECT * FROM management_requests WHERE state IN (${placeholders(states.length)})
      ORDER BY created_at ASC LIMIT ?`, [...states, limit])).map(toRequest);
  }

  async listRequests(missionId: string | null, limit: number): Promise<ManagementRequest[]> {
    const rows = missionId
      ? await this.db.query<Row>("SELECT * FROM management_requests WHERE mission_id = ? ORDER BY created_at DESC LIMIT ?", [missionId, limit])
      : await this.db.query<Row>("SELECT * FROM management_requests ORDER BY created_at DESC LIMIT ?", [limit]);
    return rows.map(toRequest);
  }

  /** 前回配達より新しい revision の依頼 (CC-MGMT-06)。 カードの要否は呼び出し側が決める。 */
  async undeliveredRequests(limit: number): Promise<ManagementRequest[]> {
    return (await this.db.query<Row>(`SELECT * FROM management_requests WHERE delivered_revision < revision
      ORDER BY updated_at ASC LIMIT ?`, [limit])).map(toRequest);
  }

  /** 配達記録は前進だけ。 古い revision の報告は無視する。 */
  async markDelivered(id: string, revision: number, messageId: string | null): Promise<ManagementRequest | null> {
    await this.db.exec(`UPDATE management_requests SET delivered_revision = ?,
      discord_message_id = COALESCE(?, discord_message_id) WHERE id = ? AND delivered_revision < ?`,
      [revision, messageId, id, revision]);
    return this.findRequest(id);
  }

  /** 終わっていない依頼 (文脈用)。 */
  async unfinishedRequests(missionId: string, limit: number): Promise<ManagementRequest[]> {
    return (await this.db.query<Row>(`SELECT * FROM management_requests WHERE mission_id = ?
      AND state NOT IN ('rejected', 'launch_failed', 'effect_confirmed', 'effect_not_met')
      ORDER BY created_at DESC LIMIT ?`, [missionId, limit])).map(toRequest);
  }
}
ManagementRepository.prototype.sourceLastSeen = contract(ManagementRepository.prototype.sourceLastSeen, { ...augurContract_510efa87, contractId: 'management-source-receipts-C-645', mode: 'observe', sample: 1, where: 'src/management/repository.ts:248', rule: 'contract-wrap', id: '510efa87' }); /* augur-inject:contract-wrap:510efa87 */
