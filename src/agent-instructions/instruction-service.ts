/**
 * 外部エージェント宛て指令の use case (spec/feature/agent-instructions-bridge.md)。
 * 登録・ポーリング・ack・結果報告・状態確認・掃除。 入力の形は API 層で検証済みのものを受ける。
 * 判定は instruction-policy.ts、 保存は AgentInstructionStore に任せる。
 *
 * @implements spec/feature/agent-instructions-bridge.md — use case
 */

import { createHash } from "node:crypto";
import type { AgentInstructionRow, AgentInstructionStore } from "../db/agent-instructions-repo.js";
import type { DbQueryable } from "../db/port/types.js";
import type { InstructionEvent } from "./instruction-events.js";
import {
  canonicalJson,
  decideAck,
  decideResult,
  isoSeconds,
  newInstructionId,
  redeliveryCutoff,
  retentionCutoff,
  storedSummary,
  withDedupeKey,
  type FinalStatus,
  type InstructionAgent,
  type InstructionStatus,
  type InstructionType,
} from "./instruction-policy.js";

export interface RegisterInput {
  agent: InstructionAgent;
  type: InstructionType;
  title: string;
  body: string;
  params: Record<string, unknown>;
}

export interface ResultInput {
  agent: InstructionAgent;
  status: FinalStatus;
  summary: string;
  detail?: Record<string, unknown> | undefined;
}

export interface DeliveredInstruction {
  id: string;
  type: string;
  title: string;
  body: string;
  params: unknown;
  createdAt: string;
}

export interface InstructionState {
  id: string;
  agent: string;
  type: string;
  title: string;
  status: InstructionStatus;
  createdAt: string;
  ackedAt: string | null;
  finishedAt: string | null;
  resultSummary: string | null;
}

/** 人が見る一覧の 1 行 (Web の「Muse 指令」)。 本文と回答の詳細も含む。 */
export interface InstructionRecord extends InstructionState {
  body: string;
  params: unknown;
  resultDetail: unknown;
}

export interface HistoryFilter {
  agent?: InstructionAgent | undefined;
  status?: InstructionStatus | undefined;
  limit: number;
}

export type AckOutcome =
  | { kind: "accepted" | "duplicate"; id: string; status: "acked"; ackedAt: string }
  | { kind: "conflict"; status: InstructionStatus }
  | { kind: "not_found" };

export type ResultOutcome =
  | { kind: "accepted" | "duplicate"; id: string; status: FinalStatus; finishedAt: string }
  | { kind: "conflict"; status: InstructionStatus }
  | { kind: "not_found" };

export interface InstructionServiceDeps {
  store: AgentInstructionStore;
  now?: () => Date;
  randomSuffix?: () => string;
  /** dedupe_key の発行元 (CC-INST-INV-11)。 既定は dk_<32 桁 hex>。 */
  dedupeToken?: () => string;
  /** 出来事の受け手 (「muse-指令」チャンネル)。 後追い・best-effort で、 失敗しても遷移は失敗させない (CC-INST-INV-08)。 */
  events?: (event: InstructionEvent) => void;
}

function withoutDedupeKey(params: unknown): Record<string, unknown> {
  if (!params || typeof params !== "object" || Array.isArray(params)) return {};
  const { dedupe_key: _ignored, ...rest } = params as Record<string, unknown>;
  return rest;
}

function parseJson(raw: string | null): unknown {
  if (raw === null) return null;
  try { return JSON.parse(raw); } catch { return null; }
}

function toState(row: AgentInstructionRow): InstructionState {
  return {
    id: row.id, agent: row.agent, type: row.type, title: row.title, status: row.status,
    createdAt: row.created_at, ackedAt: row.acked_at, finishedAt: row.finished_at, resultSummary: row.result_summary,
  };
}

export type RegisterResult = { id: string; status: "pending"; createdAt: string; dedupeKey: string };

export class InstructionService {
  private readonly now: () => Date;

  constructor(private readonly deps: InstructionServiceDeps) {
    this.now = deps.now ?? (() => new Date());
  }

  async register(input: RegisterInput): Promise<RegisterResult> {
    const inserted = await this.deps.store.withTransaction((store) => this.insertNew(store, input));
    // 出来事はトランザクションを閉じてから流す (受け手が DB を読んでもトランザクションの外になるように)。
    this.emit(inserted.event);
    return inserted.result;
  }

  /**
   * 冪等キー付き登録 (CC-INST-INV-14)。同じキー・同じ内容の再送は最初の指令を返し
   * (duplicate)、同じキーで内容が違う再送は conflict にする。応答を受け取れなかった
   * 登録者が、GET で照合せずに安全に送り直せるようにするための口。
   * キーは params.dedupe_key へ `idem:<sha256>` として確定するので、受け手の
   * 二重実行防止 (CC-INST-INV-11) とも同じキーで揃う。呼び出し側が別の
   * dedupe_key を params に入れていたら、どちらを正にするか曖昧なので conflict。
   */
  async registerIdempotent(
    input: RegisterInput,
    idempotencyKey: string,
  ): Promise<
    | { kind: "registered" | "duplicate"; result: RegisterResult & { status: InstructionStatus } }
    | { kind: "conflict"; id: string }
  > {
    const dedupeKey = `idem:${createHash("sha256").update(idempotencyKey, "utf8").digest("hex")}`;
    const given = input.params.dedupe_key;
    if (typeof given === "string" && given.trim() !== "" && given !== dedupeKey) {
      const existing = await this.deps.store.findByDedupeKey(dedupeKey);
      return { kind: "conflict", id: existing?.id ?? "" };
    }
    const normalized: RegisterInput = { ...input, params: { ...input.params, dedupe_key: dedupeKey } };
    const outcome = await this.deps.store.withTransaction(async (store) => {
      const existing = await store.findByDedupeKey(dedupeKey);
      if (existing) {
        const samePayload = existing.agent === normalized.agent
          && existing.type === normalized.type
          && existing.title === normalized.title
          && existing.body === normalized.body
          && canonicalJson(withoutDedupeKey(parseJson(existing.params))) === canonicalJson(withoutDedupeKey(normalized.params));
        if (!samePayload) return { kind: "conflict" as const, id: existing.id, event: null };
        return {
          kind: "duplicate" as const,
          result: {
            id: existing.id, status: existing.status, createdAt: existing.created_at, dedupeKey,
          },
          event: null,
        };
      }
      const inserted = await this.insertNew(store, normalized);
      return {
        kind: "registered" as const,
        result: { ...inserted.result, status: "pending" as const },
        event: inserted.event,
      };
    });
    if (outcome.event) this.emit(outcome.event);
    return outcome.kind === "conflict"
      ? { kind: "conflict", id: outcome.id }
      : { kind: outcome.kind, result: outcome.result };
  }

  /**
   * params.dedupe_key が同じ指令が既にあれば登録しない (cron 由来の指令、 CC-PT-AGENT-INV-02)。
   * 照合と挿入は 1 つの書き込みのトランザクションで行うので、 並行登録は割り込めない。
   * onRegistered は登録したときだけ、 同じトランザクションの中で呼ぶ (指令と一緒に記録する行のため)。
   */
  async registerOnce(
    input: RegisterInput & { dedupeKey: string },
    options: { onRegistered?: (tx: DbQueryable, id: string) => Promise<void> } = {},
  ): Promise<{ kind: "registered" | "duplicate"; id: string }> {
    const { dedupeKey, ...rest } = input;
    if (rest.params.dedupe_key !== dedupeKey) throw new Error("params.dedupe_key must equal dedupeKey");
    const outcome = await this.deps.store.withTransaction(async (store, tx) => {
      const existing = await store.findByDedupeKey(dedupeKey);
      if (existing) return { kind: "duplicate" as const, id: existing.id, event: null };
      const inserted = await this.insertNew(store, rest);
      await options.onRegistered?.(tx, inserted.result.id);
      return { kind: "registered" as const, id: inserted.result.id, event: inserted.event };
    });
    if (outcome.event) this.emit(outcome.event);
    return { kind: outcome.kind, id: outcome.id };
  }

  /**
   * 呼ぶ側の書き込みと指令の登録を 1 つのトランザクションにまとめる (merge return の受付など)。
   * work には指令のトランザクションの口と、 その中で登録する register を渡す。 出来事はコミットの後に流す。
   * work の中では DB 以外を待たない (トランザクションの決まり)。
   */
  async registerInTransaction<T>(
    work: (tx: DbQueryable, register: (input: RegisterInput) => Promise<RegisterResult>) => Promise<T>,
  ): Promise<T> {
    const events: InstructionEvent[] = [];
    const result = await this.deps.store.withTransaction((store, tx) => work(tx, async (input) => {
      const inserted = await this.insertNew(store, input);
      events.push(inserted.event);
      return inserted.result;
    }));
    for (const event of events) this.emit(event);
    return result;
  }

  private async insertNew(store: AgentInstructionStore, input: RegisterInput): Promise<{
    result: RegisterResult;
    event: InstructionEvent;
  }> {
    const at = this.now();
    const { params, dedupeKey } = withDedupeKey(input.params, this.deps.dedupeToken);
    const createdAt = isoSeconds(at);
    // 秒精度 + 24bit 乱数なので衝突はまず無いが、 起きたら引き直す (PK 違反で 500 にしない)。
    for (let attempt = 0; ; attempt++) {
      const id = newInstructionId(input.agent, at, this.deps.randomSuffix);
      if (await store.find(id)) {
        if (attempt >= 4) throw new Error("instruction id collision");
        continue;
      }
      await store.insert({
        id, agent: input.agent, type: input.type, title: input.title, body: input.body,
        params: JSON.stringify(params), created_at: createdAt,
      });
      return {
        result: { id, status: "pending", createdAt, dedupeKey },
        event: { kind: "registered", id, agent: input.agent, type: input.type, title: input.title, body: input.body, createdAt },
      };
    }
  }

  /** 本文・params・回答を含む 1 件 (結果の引き取りが params.job を引く)。 */
  async record(id: string): Promise<InstructionRecord | null> {
    const row = await this.deps.store.find(id);
    return row ? { ...toState(row), body: row.body, params: parseJson(row.params) ?? {}, resultDetail: parseJson(row.result_detail) } : null;
  }

  /** dedupe_key が prefix で始まり、 cutoff より前に登録されて受け取られていない (pending の) 指令。 */
  async listUnreceivedBefore(prefix: string, cutoff: Date): Promise<InstructionRecord[]> {
    return (await this.deps.store.listPendingWithDedupePrefixBefore(prefix, isoSeconds(cutoff))).map((row) => ({
      ...toState(row), body: row.body, params: parseJson(row.params) ?? {}, resultDetail: parseJson(row.result_detail),
    }));
  }

  /**
   * 受け取られていない (pending の) 指令を Cc が failed で閉じる。 acked 以降なら閉じず false。
   * 閉じた後の ack / result は既存の判定どおり 409 になる (CC-PT-AGENT-INV-05)。
   */
  async closeUnreceived(id: string, summary: string, detail: Record<string, unknown>): Promise<boolean> {
    const row = await this.deps.store.find(id);
    if (!row || row.status !== "pending") return false;
    const finishedAt = isoSeconds(this.now());
    const stored = { summary: storedSummary(summary), detail: canonicalJson(detail) };
    if (!await this.deps.store.markExpired(id, { finishedAt, ...stored })) return false;
    this.emit({
      kind: "finished", id, agent: row.agent, title: row.title, status: "failed",
      summary: stored.summary, detail: stored.detail, finishedAt,
    });
    return true;
  }

  /** params.job が一致する done の最新の要約 (前回の所見として次の指令へ渡す)。 */
  async lastDoneSummary(job: string): Promise<string | null> {
    return this.deps.store.lastDoneSummaryForJob(job);
  }

  /** 古い順に返す。 返す前に、 30 分 result の無い acked を pending に戻す (CC-INST-INV-05)。 */
  async poll(agent: InstructionAgent, status: InstructionStatus, limit: number): Promise<DeliveredInstruction[]> {
    await this.requeueStale();
    return (await this.deps.store.listByStatus(agent, status, limit)).map((row) => ({
      id: row.id, type: row.type, title: row.title, body: row.body, params: parseJson(row.params) ?? {}, createdAt: row.created_at,
    }));
  }

  async ack(id: string, agent: InstructionAgent): Promise<AckOutcome> {
    const row = await this.deps.store.find(id);
    if (!row || row.agent !== agent) return { kind: "not_found" };
    const decision = decideAck(row.status);
    if (decision === "conflict") return { kind: "conflict", status: row.status };
    if (decision === "duplicate") return { kind: "duplicate", id, status: "acked", ackedAt: row.acked_at ?? "" };
    const ackedAt = isoSeconds(this.now());
    if (!await this.deps.store.markAcked(id, ackedAt)) return this.ackAfterRace(id, agent);
    this.emit({ kind: "acked", id, agent, title: row.title, ackedAt });
    return { kind: "accepted", id, status: "acked", ackedAt };
  }

  async recordResult(id: string, input: ResultInput): Promise<ResultOutcome> {
    const row = await this.deps.store.find(id);
    if (!row || row.agent !== input.agent) return { kind: "not_found" };
    const incoming = {
      status: input.status,
      summary: storedSummary(input.summary),
      detail: input.detail === undefined ? null : canonicalJson(input.detail),
    };
    const decision = decideResult({ status: row.status, resultSummary: row.result_summary, resultDetail: row.result_detail }, incoming);
    if (decision === "conflict") return { kind: "conflict", status: row.status };
    if (decision === "duplicate") return { kind: "duplicate", id, status: input.status, finishedAt: row.finished_at ?? "" };
    const finishedAt = isoSeconds(this.now());
    if (!await this.deps.store.markFinished(id, { status: input.status, finishedAt, summary: incoming.summary, detail: incoming.detail })) {
      return this.reportAfterRace(id, input);
    }
    this.emit({
      kind: "finished", id, agent: input.agent, title: row.title, status: input.status,
      summary: incoming.summary, detail: incoming.detail, finishedAt,
    });
    return { kind: "accepted", id, status: input.status, finishedAt };
  }

  async get(id: string): Promise<InstructionState | null> {
    const row = await this.deps.store.find(id);
    return row ? toState(row) : null;
  }

  /** 新しい順の一覧 (loopback の Web 画面用)。 再配信への戻しを先に済ませ、 見えている状態を poll と揃える。 */
  async history(filter: HistoryFilter): Promise<InstructionRecord[]> {
    await this.requeueStale();
    return (await this.deps.store.listRecent(filter)).map((row) => ({
      ...toState(row), body: row.body, params: parseJson(row.params) ?? {}, resultDetail: parseJson(row.result_detail),
    }));
  }

  /** sweeper の周期で呼ぶ。 再配信への戻しと、 90 日を過ぎた終端の削除。 */
  async sweep(): Promise<{ requeued: number; purged: number }> {
    const requeued = await this.requeueStale();
    const purged = await this.deps.store.purgeFinishedBefore(retentionCutoff(this.now()));
    return { requeued, purged };
  }

  private async requeueStale(): Promise<number> {
    const now = this.now();
    const requeued = await this.deps.store.requeueAckedBefore(redeliveryCutoff(now), isoSeconds(now));
    for (const row of requeued) this.emit({ kind: "requeued", id: row.id, agent: row.agent, title: row.title });
    return requeued.length;
  }

  /** 受け手の失敗は遷移へ持ち込まない。 */
  private emit(event: InstructionEvent): void {
    try { this.deps.events?.(event); } catch { /* 受け手側で warn する。 ここでは握りつぶして遷移を守る */ }
  }

  /** 条件付き UPDATE が外れた = 判定の後に別の要求が遷移させた。 今の状態で判定し直す (1 回だけ)。 */
  private async ackAfterRace(id: string, agent: InstructionAgent): Promise<AckOutcome> {
    const row = await this.deps.store.find(id);
    if (!row || row.agent !== agent) return { kind: "not_found" };
    return row.status === "acked"
      ? { kind: "duplicate", id, status: "acked", ackedAt: row.acked_at ?? "" }
      : { kind: "conflict", status: row.status };
  }

  private async reportAfterRace(id: string, input: ResultInput): Promise<ResultOutcome> {
    const row = await this.deps.store.find(id);
    if (!row || row.agent !== input.agent) return { kind: "not_found" };
    const incoming = { status: input.status, summary: storedSummary(input.summary), detail: input.detail === undefined ? null : canonicalJson(input.detail) };
    const decision = decideResult({ status: row.status, resultSummary: row.result_summary, resultDetail: row.result_detail }, incoming);
    return decision === "duplicate"
      ? { kind: "duplicate", id, status: input.status, finishedAt: row.finished_at ?? "" }
      : { kind: "conflict", status: row.status };
  }
}
