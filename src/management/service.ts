import {
  availableHumanActions,
  autonomousEvaluationTransition,
  boundedInt,
  canRecordOutcome,
  decideIntake,
  humanTransition,
  isAutonomousEvaluationTarget,
  needsHumanAttention,
  ManagementInputError,
  optionalKey,
  optionalText,
  requireKey,
  requireEvaluationAction,
  requireKind,
  requireKindList,
  requireOrigin,
  requireProject,
  requireProjectList,
  requireSeqs,
  requireSource,
  requireStringList,
  requireText,
  requireVerdict,
  startOfJstDay,
  SUMMARY_LIMIT,
  uncoveredSeqs,
  type Decision,
  type HumanAction,
  type ManagementEvent,
  type ManagementRequest,
  type Mission,
  type RequestState,
} from "./domain.js";
import type { CircuitBreakerService } from "./circuit-breaker-service.js";
import type { DbQueryable } from "../db/port/types.js";
import type { ManagementRepository, MissionWrite } from "./repository.js";

/**
 * CDGD マネジメント層の use case。 認可 (どの主体が呼べるか) は HTTP 境界で分け、
 * ここは「任務の範囲で受け付けてよいか」「状態をどう進めるか」を決めて保存する。
 *
 * @implements spec/feature/cdgd-management.md CC-MGMT-01〜05
 */

export interface ManagementPorts {
  now: () => number;
  id: () => string;
  newToken: () => string;
  hashToken: (token: string) => string;
  /** 既存担当セッションへの追加情報 (送信試行。 配達は確認しない)。 */
  inject: (sessionId: string, text: string) => void;
  /** 対象プロジェクトで稼働中のセッション (照合の参考情報)。 */
  liveSessions: (projects: readonly string[]) => Promise<Array<{ id: string; project: string | null; branch: string | null; current_task: string | null }>>;
  departmentExists: (id: string) => Promise<boolean>;
}

export class ManagementError extends Error {
  constructor(readonly code: string, message: string, readonly status: 400 | 401 | 403 | 404 | 409 | 429) {
    super(message);
  }
}

export interface DeliveryItem {
  request: ManagementRequest;
  mission_name: string;
  actions: HumanAction[];
}

export interface SubmitResult {
  request: ManagementRequest;
  created: boolean;
}

const CC_SOURCE = "cc";

/** 変更列に記録が入ったことを知りたい側 (Gen5 の送り手など)。 保存が確定した後に呼ぶ。 */
export type ManagementEventListener = (event: ManagementEvent) => void;

/** Cc 自身が積む記録 (source = cc)。 event_key で冪等。 */
export interface InternalEventInput {
  event_key: string;
  kind: string;
  project_code: string;
  target_key: string | null;
  origin: "ai" | "system";
  summary: string;
  ref_url?: string | null;
}

export class ManagementService {
  private readonly listeners = new Set<ManagementEventListener>();

  constructor(
    readonly repo: ManagementRepository,
    private readonly ports: ManagementPorts,
    private readonly breaker?: CircuitBreakerService,
  ) {}

  // ── 任務 (CC-MGMT-01) ───────────────────────────────────────

  async createMission(body: Record<string, unknown>): Promise<{ mission: Mission; token: string }> {
    const input = await this.readMission(body);
    const token = this.ports.newToken();
    const mission = await this.repo.insertMission(this.ports.id(), input, this.ports.hashToken(token), this.ports.now());
    return { mission, token };
  }

  async updateMission(id: string, body: Record<string, unknown>): Promise<Mission> {
    const current = await this.mustMission(this.repo, id);
    const merged = { ...this.missionToBody(current), ...body };
    return (await this.repo.updateMission(id, await this.readMission(merged), this.ports.now()))!;
  }

  async setMissionStatus(id: string, status: Mission["status"]): Promise<Mission> {
    await this.mustMission(this.repo, id);
    return (await this.repo.setMissionStatus(id, status, this.ports.now()))!;
  }

  async rotateToken(id: string): Promise<{ mission: Mission; token: string }> {
    await this.mustMission(this.repo, id);
    const token = this.ports.newToken();
    const mission = (await this.repo.setMissionToken(id, this.ports.hashToken(token), this.ports.now()))!;
    return { mission, token };
  }

  async authenticate(token: string | null): Promise<Mission> {
    if (!token) throw new ManagementError("unauthorized", "Bearer トークンが必要です", 401);
    const mission = await this.repo.findMissionByTokenHash(this.ports.hashToken(token));
    if (!mission) throw new ManagementError("unauthorized", "トークンが無効です", 401);
    return mission;
  }

  // ── 変更の受付と配信 (CC-MGMT-02) ──────────────────────────

  /** 記録の購読 (spec/feature/gen5-flow-driver.md)。 戻り値で解除する。 */
  onEventRecorded(listener: ManagementEventListener): () => void {
    this.listeners.add(listener);
    return () => { this.listeners.delete(listener); };
  }

  /** 保存が確定した記録を購読側へ渡す。 購読側の失敗は受付を失敗させない。 */
  private notify(event: ManagementEvent): void {
    for (const listener of this.listeners) {
      try { listener(event); } catch { /* 購読側の失敗で受付を失敗させない (購読側が自分でログに残す) */ }
    }
  }

  /**
   * Cc 自身の記録を積む (source = cc。 外部の ingest は cc を名乗れない)。 同じ event_key は積まない。
   * Gen5 の送り手の記録 (spec/feature/gen5-flow-driver.md) が使う。
   */
  async recordInternalEvent(input: InternalEventInput): Promise<boolean> {
    const kind = requireKind(input.kind);
    const inserted = await this.repo.transaction(async (repo) => {
      if (await repo.findEventByKey(input.event_key)) return null;
      const now = this.ports.now();
      return repo.insertEvent({
        event_key: requireKey(input.event_key, "event_key"), source: CC_SOURCE, kind,
        project_code: requireProject(input.project_code), target_key: optionalKey(input.target_key ?? undefined, "target_key"),
        origin: input.origin, parent_request_id: null,
        summary: requireText(input.summary, "summary", SUMMARY_LIMIT), ref_url: input.ref_url ?? null,
        observed_at: now, created_at: now,
      });
    });
    if (inserted) this.notify(inserted);
    return inserted !== null;
  }

  /** The authenticated Ingenium intake already validates run and game identifiers. */
  async recordPlaytestReview(input: {
    event_key: string; source: "ig"; kind: "playtest-review"; project_code: string;
    target_key: string; origin: "ai"; summary: string;
  }): Promise<void> {
    const inserted = await this.repo.transaction(async (repo) => {
      if (await repo.findEventByKey(input.event_key)) return null;
      const now = this.ports.now();
      return repo.insertEvent({ ...input, parent_request_id: null, ref_url: null, observed_at: now, created_at: now });
    });
    if (inserted) this.notify(inserted);
  }

  async ingestEvent(body: Record<string, unknown>): Promise<{ event: ManagementEvent; created: boolean }> {
    const now = this.ports.now();
    const input = {
      event_key: requireKey(body.event_key, "event_key"),
      source: requireSource(body.source),
      kind: requireKind(body.kind),
      project_code: requireProject(body.project_code),
      target_key: optionalKey(body.target_key, "target_key"),
      origin: requireOrigin(body.origin),
      parent_request_id: optionalKey(body.parent_request_id, "parent_request_id"),
      summary: requireText(body.summary, "summary", SUMMARY_LIMIT),
      ref_url: optionalText(body.ref_url, "ref_url", 1_000),
      observed_at: boundedInt(body.observed_at, "observed_at", now, 0, Number.MAX_SAFE_INTEGER),
    };
    if (input.source === CC_SOURCE) throw new ManagementError("reserved_source", "source=cc は Cc 自身の記録に予約されています", 400);
    const result = await this.repo.transaction(async (repo) => {
      const existing = await repo.findEventByKey(input.event_key);
      if (existing) {
        const same = existing.source === input.source && existing.kind === input.kind
          && existing.project_code === input.project_code && existing.origin === input.origin
          && existing.summary === input.summary && existing.target_key === input.target_key;
        if (!same) throw new ManagementError("event_key_conflict", "event_key が別の内容で使われています", 409);
        return { event: existing, created: false };
      }
      return { event: await repo.insertEvent({ ...input, created_at: now }), created: true };
    });
    if (result.created) this.notify(result.event);
    return result;
  }

  async changes(mission: Mission, after: number | null, limit: number) {
    const from = after ?? await this.repo.acknowledgedSeq(mission.id);
    const events = await this.repo.eventsForProjects(mission.project_codes, from, limit);
    return {
      after: from,
      events,
      next_after: events.length ? events[events.length - 1]!.seq : from,
      sources: await this.repo.sourceLastSeen(mission.project_codes),
    };
  }

  async context(mission: Mission) {
    const acknowledged = await this.repo.acknowledgedSeq(mission.id);
    return {
      mission: publicMission(mission),
      acknowledged_seq: acknowledged,
      pending_changes: await this.repo.countPending(mission.project_codes, acknowledged),
      requests: await this.repo.unfinishedRequests(mission.id, 50),
      decisions: await this.repo.recentDecisions(mission.id, 20),
      live_sessions: await this.ports.liveSessions(mission.project_codes),
      sources: await this.repo.sourceLastSeen(mission.project_codes),
      limits: {
        active_requests: await this.repo.countActive(mission.id),
        max_open_requests: mission.max_open_requests,
        requests_today: await this.repo.countSince(mission.id, startOfJstDay(this.ports.now())),
        daily_request_limit: mission.daily_request_limit,
      },
    };
  }

  // ── 判断と処理済み位置 (R5 / CC-MGMT-INV-04) ───────────────

  async recordDecision(mission: Mission, body: Record<string, unknown>): Promise<{ decision: Decision; created: boolean }> {
    this.requireActive(mission);
    const key = requireKey(body.decision_key, "decision_key");
    const verdict = requireVerdict(body.verdict);
    const seqs = requireSeqs(body.evidence_seqs);
    const rationale = requireText(body.rationale, "rationale");
    return this.repo.transaction(async (repo) => {
      const existing = await repo.findDecision(mission.id, key);
      if (existing) {
        if (existing.verdict !== verdict || existing.rationale !== rationale
          || existing.evidence_seqs.join(",") !== seqs.join(",")) {
          throw new ManagementError("decision_key_conflict", "decision_key が別の内容で使われています", 409);
        }
        return { decision: existing, created: false };
      }
      await this.requireVisible(repo, mission, seqs);
      const decision = await repo.insertDecision({
        id: this.ports.id(), mission_id: mission.id, decision_key: key, verdict,
        evidence_seqs: seqs, rationale, request_id: null, created_at: this.ports.now(),
      });
      return { decision, created: true };
    });
  }

  async acknowledge(mission: Mission, body: Record<string, unknown>): Promise<{ acknowledged_seq: number }> {
    const upto = boundedInt(body.seq, "seq", 0, 1, Number.MAX_SAFE_INTEGER);
    return this.repo.transaction(async (repo) => {
      const current = await repo.acknowledgedSeq(mission.id);
      if (upto <= current) return { acknowledged_seq: current };
      const pending = await repo.pendingSeqs(mission.project_codes, current, upto);
      const missing = uncoveredSeqs(pending, await repo.coveredSeqs(mission.id, current));
      if (missing.length) {
        throw new ManagementError("undecided_changes",
          `判断も依頼も記録されていない変更があります: ${missing.slice(0, 20).join(", ")}`, 409);
      }
      return { acknowledged_seq: await repo.advanceAcknowledged(mission.id, upto, this.ports.now()) };
    });
  }

  // ── 依頼 (CC-MGMT-04) ──────────────────────────────────────

  async submitRequest(mission: Mission, body: Record<string, unknown>): Promise<SubmitResult> {
    const now = this.ports.now();
    const input = {
      request_key: requireKey(body.request_key, "request_key"),
      kind: requireKind(body.kind),
      project_code: requireProject(body.project_code),
      target_key: requireKey(body.target_key, "target_key"),
      purpose: requireText(body.purpose, "purpose"),
      completion_criteria: requireText(body.completion_criteria, "completion_criteria"),
      evidence_seqs: requireSeqs(body.evidence_seqs),
      rationale: requireText(body.rationale, "rationale"),
    };
    let attachedTo: ManagementRequest | null = null;
    const result = await this.repo.transaction(async (repo, tx): Promise<SubmitResult> => {
      const existing = await repo.findRequestByKey(mission.id, input.request_key);
      if (existing) {
        const same = existing.kind === input.kind && existing.project_code === input.project_code
          && existing.target_key === input.target_key && existing.purpose === input.purpose
          && existing.completion_criteria === input.completion_criteria
          && existing.evidence_seqs.join(",") === input.evidence_seqs.join(",");
        if (!same) throw new ManagementError("request_key_conflict", "request_key が別の依頼で使われています", 409);
        return { request: existing, created: false };
      }
      if (this.breaker && (await this.breaker.on(tx).snapshot()).status === "OPEN") {
        throw new ManagementError("circuit_breaker_open", "自走ループが遮断中です", 409);
      }
      const evidence = await repo.eventsBySeq(mission.project_codes, input.evidence_seqs);
      const verdict = decideIntake({
        mission,
        kind: input.kind,
        project_code: input.project_code,
        evidence,
        evidenceSeqs: input.evidence_seqs,
        sameTargetOpen: await repo.findOpenForTarget(input.project_code, input.target_key, input.kind),
        activeCount: await repo.countActive(mission.id),
        todayCount: await repo.countSince(mission.id, startOfJstDay(now)),
      });
      if (verdict.kind === "reject") {
        throw new ManagementError(verdict.code, verdict.message, verdict.code === "mission_stopped" ? 403 : 409);
      }
      if (verdict.kind === "attach") attachedTo = verdict.parent;
      const request = await repo.insertRequest({
        id: this.ports.id(), mission_id: mission.id, ...input,
        state: verdict.kind === "attach" ? "attached" : verdict.state,
        attached_to: verdict.kind === "attach" ? verdict.parent.id : null,
        session_id: verdict.kind === "attach" ? verdict.parent.session_id : null,
        spawn_id: null, launch_deadline_at: null, outcome_summary: null, outcome_refs: [],
        human_note: null, error: null, created_at: now, updated_at: now, revision: 1,
        delivered_revision: 0, discord_message_id: null,
      });
      await repo.insertDecision({
        id: this.ports.id(), mission_id: mission.id, decision_key: `request:${input.request_key}`,
        verdict: verdict.kind === "attach" ? "attach" : "request", evidence_seqs: input.evidence_seqs,
        rationale: input.rationale, request_id: request.id, created_at: now,
      });
      await this.appendLifecycle(request, `request_${request.state}`, `依頼 ${request.request_key} を受け付けました (${request.state})`, "system", repo);
      return { request, created: true };
    });
    const parent = attachedTo as ManagementRequest | null;
    if (result.created && parent?.session_id && parent.state === "dispatched") {
      this.ports.inject(parent.session_id, attachText(result.request));
    }
    return result;
  }

  async getRequest(mission: Mission, keyOrId: string, repo: ManagementRepository = this.repo): Promise<ManagementRequest> {
    const request = await repo.findRequestByKey(mission.id, keyOrId) ?? await repo.findRequest(keyOrId);
    if (!request || request.mission_id !== mission.id) throw new ManagementError("not_found", "依頼が見つかりません", 404);
    return request;
  }

  // ── 成果・受入 (CC-MGMT-05) ─────────────────────────────────

  /** 担当セッション本人だけが成果を記録できる。 */
  async recordOutcome(requestId: string, body: Record<string, unknown>): Promise<ManagementRequest> {
    const sessionId = requireText(body.session_id, "session_id", 200);
    const summary = requireText(body.summary, "summary", SUMMARY_LIMIT);
    const refs = requireStringList(body.refs, "refs", 20);
    const request = await this.repo.findRequest(requestId);
    if (!request) throw new ManagementError("not_found", "依頼が見つかりません", 404);
    if (request.session_id !== sessionId) throw new ManagementError("not_assignee", "担当セッションではありません", 403);
    if (!canRecordOutcome(request.state)) {
      throw new ManagementError("invalid_state", `状態 ${request.state} では成果を記録できません`, 409);
    }
    return this.repo.transaction(async (repo) => {
      const next = await repo.transition(request, { state: "outcome_recorded", outcome_summary: summary, outcome_refs: refs }, this.ports.now());
      if (!next) throw new ManagementError("conflict", "依頼が同時に更新されました。読み直してください", 409);
      await this.appendLifecycle(next, "request_outcome_recorded", `依頼 ${next.request_key} の成果が記録されました (受入待ち)`, "system", repo);
      return next;
    });
  }

  async evaluateRequest(authenticated: Mission, key: string, body: Record<string, unknown>): Promise<ManagementRequest> {
    const action = requireEvaluationAction(body.action);
    const note = optionalText(body.note, "note", 1000);
    const evidence = action === "accept" && body.evidence_seqs === undefined ? [] : requireSeqs(body.evidence_seqs);
    return this.repo.transaction(async (repo, tx) => {
      const mission = await this.mustMission(repo, authenticated.id);
      if (mission.token_hash !== authenticated.token_hash) throw new ManagementError("unauthorized", "トークンが無効です", 401);
      this.requireActive(mission);
      const request = await this.getRequest(mission, key, repo);
      if (!isAutonomousEvaluationTarget(mission, request) || request.state === "waiting_human") {
        throw new ManagementError("autonomous_evaluation_forbidden", "この依頼は dots から評価できません", 403);
      }
      const nextState = autonomousEvaluationTransition(mission, request, action, evidence);
      if (!nextState) throw new ManagementError("invalid_state", `状態 ${request.state} では ${action} できません`, 409);
      if (evidence.length) await this.requireVisible(repo, mission, evidence);
      const entry = `[ai:dots] ${action}${evidence.length ? ` (evidence_seqs=${evidence.join(",")})` : ""}${note ? `: ${note}` : ""}`;
      return this.persistAction(repo, tx, request, mission, nextState, entry, `依頼 ${request.request_key} を [ai:dots] が ${action} しました`, "ai");
    });
  }

  /** 人間の管理面からの操作 (CC-MGMT-INV-07)。 */
  async humanAction(requestId: string, action: HumanAction, body: Record<string, unknown>): Promise<ManagementRequest> {
    const actor = requireText(body.actor, "actor", 200);
    const note = optionalText(body.note, "note");
    return this.repo.transaction(async (repo, tx) => {
      const request = await repo.findRequest(requestId);
      if (!request) throw new ManagementError("not_found", "依頼が見つかりません", 404);
      const mission = await this.mustMission(repo, request.mission_id);
      const nextState = humanTransition(request.state, action, mission.requires_effect_check);
      if (!nextState) throw new ManagementError("invalid_state", `状態 ${request.state} では ${action} できません`, 409);
      const entry = `${action} by ${actor}${note ? `: ${note}` : ""}`;
      return this.persistAction(repo, tx, request, mission, nextState, entry, `依頼 ${request.request_key} を人間が ${action} しました`, "system");
    });
  }

  private async persistAction(
    repo: ManagementRepository, tx: DbQueryable,
    request: ManagementRequest, mission: Mission, nextState: RequestState, entry: string, summary: string, origin: "ai" | "system",
  ): Promise<ManagementRequest> {
    const next = await repo.transition(request, {
      state: nextState,
      human_note: [request.human_note, entry].filter(Boolean).join("\n"),
    }, this.ports.now());
    if (!next) throw new ManagementError("conflict", "依頼が同時に更新されました。読み直してください", 409);
    await this.appendLifecycle(next, `request_${nextState}`, summary, origin, repo);
    const breaker = this.breaker?.on(tx);
    if (nextState === "effect_not_met") await breaker?.recordFailure(next);
    if (nextState === "effect_confirmed" || (nextState === "accepted" && !mission.requires_effect_check)) await breaker?.recordSuccess(next);
    return next;
  }

  async recordLaunchFailure(request: ManagementRequest, error: string, summary: string): Promise<void> {
    await this.repo.transaction(async (repo, tx) => {
      const failed = await repo.transition(request, { state: "launch_failed", error }, this.ports.now());
      if (!failed) return;
      await this.appendLifecycle(failed, "request_launch_failed", summary, "system", repo);
      await this.breaker?.on(tx).recordFailure(failed);
    });
  }

  /**
   * 人間向けカードの配達候補 (CC-MGMT-06)。 カードが要らない変化はここで配達済みにして
   * 次回から返さない。 カードがある依頼は状態が何であれ編集対象として返す。
   */
  async deliveries(limit = 20): Promise<DeliveryItem[]> {
    const items: DeliveryItem[] = [];
    for (const request of await this.repo.undeliveredRequests(limit * 2)) {
      const mission = await this.repo.findMission(request.mission_id);
      const effect = mission?.requires_effect_check ?? false;
      if (!request.discord_message_id && !needsHumanAttention(request.state, effect, mission !== null && isAutonomousEvaluationTarget(mission, request))) {
        await this.repo.markDelivered(request.id, request.revision, null);
        continue;
      }
      items.push({ request, mission_name: mission?.name ?? "(削除済み任務)", actions: availableHumanActions(request.state, effect) });
      if (items.length >= limit) break;
    }
    return items;
  }

  async recordDelivery(id: string, body: Record<string, unknown>): Promise<ManagementRequest> {
    const revision = boundedInt(body.revision, "revision", 0, 1, Number.MAX_SAFE_INTEGER);
    const messageId = body.message_id === undefined || body.message_id === null ? null : requireText(body.message_id, "message_id", 32);
    if (messageId !== null && !/^\d{1,25}$/.test(messageId)) throw new ManagementInputError("invalid_input", "message_id が不正です");
    const request = await this.repo.findRequest(id);
    if (!request) throw new ManagementError("not_found", "依頼が見つかりません", 404);
    return (await this.repo.markDelivered(id, revision, messageId))!;
  }

  /** 管理画面用: 依頼と、その状態で押せる操作。 */
  async listRequestsWithActions(missionId: string | null, limit: number): Promise<DeliveryItem[]> {
    const missions = new Map((await this.repo.listMissions()).map((m) => [m.id, m]));
    return (await this.repo.listRequests(missionId, limit)).map((request) => {
      const mission = missions.get(request.mission_id);
      return { request, mission_name: mission?.name ?? "(削除済み任務)", actions: availableHumanActions(request.state, mission?.requires_effect_check ?? false) };
    });
  }

  /** Cc 自身の状態変化を変更列へ積む (source=cc)。 repo: 呼ぶ側のトランザクションに載せるときに渡す。 */
  async appendLifecycle(
    request: ManagementRequest, kind: string, summary: string, origin: "ai" | "system" = "system", repo: ManagementRepository = this.repo,
  ): Promise<void> {
    const key = `cc:${request.id}:${request.revision}:${kind}`;
    if (await repo.findEventByKey(key)) return;
    await repo.insertEvent({
      event_key: key, source: CC_SOURCE, kind: kind.slice(0, 41), project_code: request.project_code,
      target_key: request.target_key, origin, parent_request_id: request.id,
      summary, ref_url: null, observed_at: this.ports.now(), created_at: this.ports.now(),
    });
  }

  // ── 内部 ──────────────────────────────────────────────────

  private requireActive(mission: Mission): void {
    if (mission.status !== "active") throw new ManagementError("mission_stopped", "任務は停止中です", 403);
  }

  private async requireVisible(repo: ManagementRepository, mission: Mission, seqs: number[]): Promise<void> {
    const found = await repo.eventsBySeq(mission.project_codes, seqs);
    if (found.length !== seqs.length) {
      throw new ManagementError("evidence_not_visible", "根拠に任務から見えないイベントが含まれています", 409);
    }
  }

  private async mustMission(repo: ManagementRepository, id: string): Promise<Mission> {
    const mission = await repo.findMission(id);
    if (!mission) throw new ManagementError("not_found", "任務が見つかりません", 404);
    return mission;
  }

  private async readMission(body: Record<string, unknown>): Promise<MissionWrite> {
    const departmentId = optionalText(body.department_id, "department_id", 200);
    if (departmentId && !await this.ports.departmentExists(departmentId)) {
      throw new ManagementError("department_not_found", "部署が見つかりません", 400);
    }
    const allowed = requireKindList(body.allowed_kinds, "allowed_kinds", true);
    const gated = requireKindList(body.human_gate_kinds ?? [], "human_gate_kinds", true);
    if (allowed.length + gated.length === 0) {
      throw new ManagementInputError("invalid_input", "allowed_kinds か human_gate_kinds のどちらかに 1 件以上必要です");
    }
    return {
      name: requireText(body.name, "name", 100),
      department_id: departmentId,
      project_codes: requireProjectList(body.project_codes),
      goal: requireText(body.goal, "goal"),
      allowed_kinds: allowed.filter((k) => !gated.includes(k)),
      human_gate_kinds: gated,
      requires_effect_check: body.requires_effect_check === true,
      allow_ai_only_evidence: body.allow_ai_only_evidence === true,
      autonomous_evaluation: body.autonomous_evaluation === true,
      max_open_requests: boundedInt(body.max_open_requests, "max_open_requests", 3, 1, 20),
      daily_request_limit: boundedInt(body.daily_request_limit, "daily_request_limit", 10, 1, 200),
      review_interval_minutes: boundedInt(body.review_interval_minutes, "review_interval_minutes", 60, 5, 1_440),
    };
  }

  private missionToBody(mission: Mission): Record<string, unknown> {
    const { token_hash: _hash, ...rest } = mission;
    return rest as unknown as Record<string, unknown>;
  }
}

/** トークン hash を外へ出さない。 */
export function publicMission(mission: Mission): Omit<Mission, "token_hash"> {
  const { token_hash: _hash, ...rest } = mission;
  return rest;
}

function attachText(request: ManagementRequest): string {
  return [
    `[CDGD マネジメント] 担当中の依頼に追加情報があります (依頼 ${request.attached_to} への合流: ${request.request_key})。`,
    `目的: ${request.purpose}`,
    `完了条件: ${request.completion_criteria}`,
    `理由: ${request.rationale}`,
    "担当範囲内で取り込み、成果記録に反映してください。新しい作業を別途始めないでください。",
  ].join("\n");
}
