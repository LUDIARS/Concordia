/**
 * 依頼窓口の受付・一覧の use case (spec/feature/request-desk.md)。
 * Web と Discord は同じ submit を呼ぶ (CC-V5-INV-07)。判定は desk-request-policy.ts、保存は DeskRepository。
 *
 * @implements spec/feature/request-desk.md — 受付 (CC-V5-INV-01)
 */
import {
  DESK_REQUESTER_MAX_CHARS,
  decideSubmission,
  deskBodyProblem,
  originOfRequestKey,
  type DeskProvider,
  type DeskRequest,
} from "./desk-request-policy.js";
import type { DeskRepository } from "./repository.js";
import type { DeskDelegationRun } from "./project-control-delegation.js";
import type { DeskProject } from "./routing-policy.js";
import type { Awaitable } from "../shared/awaitable.js";
import type { DbQueryable } from "../db/port/types.js";

export interface SubmitDeskInput {
  requestKey: string;
  requester: string;
  provider: DeskProvider;
  body: string;
  project?: string;
}

export type SubmitDeskOutcome =
  | { kind: "created" | "existing"; request: DeskRequest }
  | { kind: "conflict"; request: DeskRequest }
  | { kind: "invalid"; problem: string }
  | { kind: "disabled" };

export interface DeskServicePorts {
  now: () => number;
  id: () => string;
  isEnabled: () => boolean;
  projects?: () => DeskProject[];
  canClaim?: (sessionId: string, project: DeskProject) => Awaitable<boolean>;
  delegationRun?: (requestId: string) => Awaitable<DeskDelegationRun | null>;
  requestForChildSession?: (sessionId: string) => Promise<string | null>;
}

export class DeskService {
  constructor(readonly repo: DeskRepository, private readonly ports: DeskServicePorts) {}

  /**
   * 受け付ける。 tx を渡すと、 呼ぶ側が開いた書き込みのトランザクションの中で行う (受付と同じトランザクションで
   * 別の表へ書く呼び出し元のため)。
   */
  async submit(input: SubmitDeskInput, tx?: DbQueryable): Promise<SubmitDeskOutcome> {
    const origin = originOfRequestKey(input.requestKey);
    if (!origin) return { kind: "invalid", problem: "受付キーの形が違います" };
    const problem = deskBodyProblem(input.body);
    if (problem) return { kind: "invalid", problem };
    const requester = input.requester.trim().slice(0, DESK_REQUESTER_MAX_CHARS) || "unknown";
    const write = async (repo: DeskRepository): Promise<SubmitDeskOutcome> => {
      const existing = await repo.findByKey(input.requestKey);
      const decision = decideSubmission(existing, input);
      // 受付済みの再送は OFF 後でも既存を返す (結果不明の照合を止めない)。
      if (decision === "existing") return { kind: "existing", request: existing! };
      if (decision === "conflict") return { kind: "conflict", request: existing! };
      if (!this.ports.isEnabled()) return { kind: "disabled" };
      const request = await repo.insert({
        id: this.ports.id(), request_key: input.requestKey, origin, requester, provider: input.provider, body: input.body.trim(),
        routing_enabled: this.ports.projects ? 1 : 0, requested_project: input.project?.trim().toLowerCase() || null,
      }, this.ports.now());
      return { kind: "created", request };
    };
    return tx ? write(this.repo.on(tx)) : this.repo.transaction(write);
  }

  projects(): Array<Pick<DeskProject, "code" | "name">> {
    return (this.ports.projects?.() ?? []).map(({ code, name }) => ({ code, name }));
  }

  selectProject(id: string, code: string): Promise<DeskRequest | null> {
    const project = this.project(code);
    if (!project) return Promise.resolve(null);
    // 読んでから書くまでを 1 つのトランザクションで行う (読んだ後に別の遷移が割り込まない)。
    return this.repo.transaction(async (repo) => {
      const request = await repo.find(id);
      if (request?.routing_issue !== "project") return null;
      return repo.transition(request, { project_code: project.code, routing_issue: null, error: null }, this.ports.now());
    });
  }

  retryLaunch(id: string): Promise<DeskRequest | null> {
    return this.repo.transaction(async (repo) => {
      const request = await repo.find(id);
      if (!request || request.routing_issue !== "launch") return null;
      return repo.transition(request, {
        state: "accepted", routing_issue: null, error: null, retry_at: 0,
      }, this.ports.now());
    });
  }

  async claim(id: string, sessionId: string): Promise<DeskRequest | null> {
    const request = await this.repo.find(id);
    if (request?.state !== "running" || request.session_id !== sessionId || !request.task_reference) return null;
    const project = this.project(request.project_code ?? "");
    if (!project || project.repoPath !== request.routing_repo || !await this.ports.canClaim?.(sessionId, project)) return null;
    if (request.delivery === "claimed") return request;
    if (request.delivery !== "sending" && request.delivery !== "sent") return null;
    // canClaim は DB の外 (セッションの照合) を待つのでトランザクションの外で行い、 書き込みは revision の CAS で守る。
    return this.repo.transition(request, { delivery: "claimed", routing_issue: null, error: null }, this.ports.now());
  }

  private project(code: string): DeskProject | null {
    return this.ports.projects?.().find((item) => item.code.toLowerCase() === code.trim().toLowerCase()) ?? null;
  }

  list(limit = 50): Promise<DeskRequest[]> {
    return this.repo.list(Math.max(1, Math.min(limit, 200)));
  }

  get(id: string): Promise<DeskRequest | null> {
    return this.repo.find(id);
  }

  async delegationRun(id: string): Promise<DeskDelegationRun | null> {
    return await this.ports.delegationRun?.(id) ?? null;
  }

  async findBySession(sessionId: string): Promise<DeskRequest | null> {
    const requestId = await this.ports.requestForChildSession?.(sessionId);
    return (requestId ? await this.repo.find(requestId) : null) ?? await this.repo.findBySession(sessionId);
  }

  attachThread(id: string, threadId: string): Promise<boolean> {
    return this.repo.attachThread(id, threadId);
  }
}
