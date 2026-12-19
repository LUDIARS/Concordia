/**
 * `ProposalLaunchPort` の Concordia 内実装 (段 1 の `OwnerTicketService` + 既存の `spawnSession` / `recordPendingDelegationSpawn`)。
 *
 * - 新しい起動の実装を作らず、既存の `spawnSession` と `recordPendingDelegationSpawn` を使う。
 * - `claude` は provider `"claude"`、`neon` は provider `"agy"` (`--model gemini-4-neon`、既存の Neon 起動規約)。
 * - pending spawn に `launchOrigin` (`self`)・`ownerTicketId`・`launchProposalId` を記録し、
 *   Lictor からのセッション登録時に metadata へ焼く。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 */

import { randomUUID } from "node:crypto";
import type { DbTransaction } from "../db/port/types.js";
import { interactiveSpawnEnvironment } from "../control/interactive-spawn-env.js";
import {
  forgetPendingDelegationSpawnBySpawnId,
  recordPendingDelegationSpawn,
} from "../control/pending-delegation-spawns.js";
import { spawnSession, type SpawnProvider, type SpawnRequest, type SpawnResult } from "../control/spawner.js";
import { INITIAL_GEMINI_ROLE_MODELS } from "../model-catalog/role-policy.js";
import type { OwnerTicketService } from "../personal-contract/owner-ticket-service.js";
import type { Awaitable } from "../shared/awaitable.js";
import type {
  IssueProposalTicketInput,
  IssueProposalTicketResult,
  LaunchCommanderInput,
  LaunchCommanderResult,
  ProposalLaunchPort,
} from "./launch-port.js";
import { issuedViaForProposalKind, type LaunchCommander } from "./proposal-domain.js";

export interface CommanderSpawnSpec {
  readonly provider: SpawnProvider;
  readonly args: string[];
  readonly callName: string;
}

/** 司令塔名から既存の Lictor spawn 仕様 (provider / args / callName) を決める。 */
export function resolveCommanderSpawnSpec(commander: LaunchCommander): CommanderSpawnSpec {
  if (commander === "neon") {
    return {
      provider: "agy",
      args: ["--model", INITIAL_GEMINI_ROLE_MODELS.neon],
      callName: "neon",
    };
  }
  return {
    provider: "claude",
    args: [],
    callName: "claude",
  };
}

class CommanderSpawnRejectedError extends Error {
  constructor(message: string) {
    super(message);
    this.name = "CommanderSpawnRejectedError";
  }
}

export interface OwnerTicketLaunchAdapterDeps {
  readonly ownerTickets: Pick<OwnerTicketService, "issueAndConsume" | "launchWithTicket">;
  /** プロジェクト名・コードから作業ディレクトリを解決する。空なら起動失敗として扱う。 */
  readonly resolveProjectCwd: (project: string | null) => Awaitable<string | null>;
  /** 司令塔への依頼文を一時ファイルへ書き出す (`delegationService.writeAdHocPrompt`)。 */
  readonly writePrompt: (text: string) => Promise<string>;
  /** 起動関数の差し替え (テスト用)。既定は既存の `spawnSession`。 */
  readonly spawn?: (req: SpawnRequest) => Awaitable<SpawnResult>;
  readonly generateSpawnId?: () => string;
}

export class OwnerTicketLaunchAdapter implements ProposalLaunchPort {
  private readonly spawnFn: (req: SpawnRequest) => Awaitable<SpawnResult>;
  private readonly generateSpawnId: () => string;

  constructor(private readonly deps: OwnerTicketLaunchAdapterDeps) {
    this.spawnFn = deps.spawn ?? spawnSession;
    this.generateSpawnId = deps.generateSpawnId ?? randomUUID;
  }

  async issueAndConsumeTicket(
    input: IssueProposalTicketInput,
    tx: DbTransaction,
  ): Promise<IssueProposalTicketResult> {
    const issued = await this.deps.ownerTickets.issueAndConsume(
      {
        issuedVia: input.issuedVia ?? issuedViaForProposalKind(input.proposalKind),
        evidence: input.evidence,
        issuedBy: input.issuedBy,
        proposalId: input.proposalId,
        requestId: input.requestId,
        project: input.project,
        nowMs: input.nowMs,
      },
      tx,
    );
    return {
      ticketId: issued.ticket.id,
      created: issued.created,
    };
  }

  async launchCommanderWithTicket(input: LaunchCommanderInput): Promise<LaunchCommanderResult> {
    try {
      const outcome = await this.deps.ownerTickets.launchWithTicket<{ spawnId: string }>(
        input.ticketId,
        async ({ ticket, origin }) => {
          const cwd = (await this.deps.resolveProjectCwd(input.project))?.trim() || null;
          if (!cwd) {
            throw new CommanderSpawnRejectedError(
              input.project
                ? `project cwd could not be resolved for ${input.project}`
                : "workspace root / project cwd is not configured",
            );
          }
          const spec = resolveCommanderSpawnSpec(input.commander);
          const spawnId = this.generateSpawnId();
          const promptFile = await this.deps.writePrompt(input.prompt);

          recordPendingDelegationSpawn({
            cwd,
            spawnId,
            callName: spec.callName,
            project: input.project,
            startupInjectText: input.prompt,
            promptFilePath: promptFile,
            launchOrigin: origin,
            ownerTicketId: ticket.id,
            launchProposalId: input.proposalId,
            ...(input.ownerEntry ? { ownerEntry: input.ownerEntry } : {}),
          });

          const spawnResult = await this.spawnFn({
            provider: spec.provider,
            origin,
            args: spec.args,
            cwd,
            cwdProvided: true,
            spawnId,
            title: `実装 ${input.title.slice(0, 40)}`,
            env: interactiveSpawnEnvironment(spec.provider, promptFile),
          });

          if (!spawnResult.ok) {
            forgetPendingDelegationSpawnBySpawnId(spawnId);
            throw new CommanderSpawnRejectedError(spawnResult.error);
          }

          return {
            launchedSessionId: null,
            result: { spawnId },
          };
        },
      );

      return {
        ok: true,
        launchedSessionId: outcome.launchedSessionId,
        spawnId: outcome.result?.spawnId ?? "",
        launchOrigin: outcome.origin,
        replayed: outcome.replayed,
      };
    } catch (err) {
      if (err instanceof CommanderSpawnRejectedError) {
        return { ok: false, error: err.message };
      }
      const message = err instanceof Error ? err.message : String(err);
      return { ok: false, error: message || "commander launch failed" };
    }
  }
}
