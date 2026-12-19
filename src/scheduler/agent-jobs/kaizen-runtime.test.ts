import { describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../../tests/helpers/db.js";
import { InstructionService } from "../../agent-instructions/instruction-service.js";
import { syncControlCards } from "../../control-cards/card-sync.js";
import { ControlCardsRepository } from "../../control-cards/repository.js";
import { createCardSources } from "../../control-cards/sources.js";
import { SqliteAgentInstructionStore } from "../../db/agent-instructions-repo.js";
import { OwnerTicketsRepo } from "../../db/owner-tickets-repo.js";
import { OwnerTicketLaunchAdapter } from "../../launch-proposals/owner-ticket-launch-adapter.js";
import { LaunchProposalsRepository } from "../../launch-proposals/repository.js";
import { LaunchProposalsService } from "../../launch-proposals/service.js";
import { OwnerTicketService } from "../../personal-contract/owner-ticket-service.js";
import type { SpawnRequest } from "../../control/spawner.js";
import { createKaizenCloudPorts, type KaizenCloud } from "./kaizen-cloud.js";
import { createKaizenRuntime } from "./kaizen-runtime.js";
import { createKaizenStore } from "./kaizen-store.js";

describe("scheduled kaizen lifecycle (段 4: 提案とカードのみを作成し自動投入しない)", () => {
  it.each(["kaizen-daily", "deps-sweep-daily"] as const)(
    "受け入れ条件 1: %s の結果を適用してもクラウド投入も委託も起きず、kaizen-fix 提案と kaizen-proposal カードだけができる",
    async (job) => {
      vi.useFakeTimers();
      const db = makeTestDb();
      const port = testDbPort(db);
      const store = createKaizenStore(port);
      const instructions = new InstructionService({ store: new SqliteAgentInstructionStore(port) });
      const cardsRepo = new ControlCardsRepository(port);
      const proposalsRepo = new LaunchProposalsRepository(port);
      const ownerTickets = new OwnerTicketService(new OwnerTicketsRepo(port));
      const spawns: SpawnRequest[] = [];
      let cardSeq = 0;

      const cardSources = createCardSources(port, {
        projectOf: () => "Cc",
        webUrl: (path) => `http://cc${path}`,
        activeSessions: async () => [],
      });
      const syncCards = () =>
        syncControlCards({
          repo: cardsRepo,
          sources: cardSources,
          sessionEnded: () => false,
          now: Date.now,
          id: () => `card-${++cardSeq}`,
          log: { warn: () => {} },
        });
      const launchProposals = new LaunchProposalsService({
        store: proposalsRepo,
        launchPort: new OwnerTicketLaunchAdapter({
          ownerTickets,
          resolveProjectCwd: () => "/cc",
          writePrompt: async () => "/tmp/prompt.md",
          spawn: (req) => {
            spawns.push(req);
            return { ok: true, pid: 101, command: ["lictor", req.provider] };
          },
        }),
        onProposalSettled: async () => {
          await syncCards();
        },
      });

      const depsSweep = job === "deps-sweep-daily";
      const proposed = {
        kind: "cloud_fix",
        title: depsSweep ? "example を更新" : "集計の修正",
        reason: depsSweep ? "修正版 1.2.4 が必要" : "失敗が3件",
        target_repo: "Cc",
        instruction: depsSweep ? "example を 1.2.3 から 1.2.4 に更新" : "重複を除く",
      };
      const register = async (key: string, options: Parameters<InstructionService["registerOnce"]>[1] = {}) =>
        instructions.registerOnce(
          {
            dedupeKey: key,
            params: { job, dedupe_key: key, data: { repos: [{ code: "Cc" }] } },
            type: "run_task",
            agent: "dots",
            title: job,
            body: "Review",
          },
          options,
        );
      const finish = async (id: string) =>
        instructions.recordResult(id, {
          agent: "dots",
          status: "done",
          summary: "提案",
          detail: { proposals: depsSweep ? [proposed, proposed, { ...proposed, target_repo: "Li" }] : [proposed] },
        });

      await finish((await register(`cron:${job}:spoofed`)).id);
      const registration = () => register(`cron:${job}:trusted`, { onRegistered: (tx, id) => store.track(tx, id) });
      const trusted = await registration();
      expect((await registration()).id).toBe(trusted.id);
      await finish(trusted.id);

      const createTask = vi.fn(async () => ({
        repoPath: "/cc",
        title: proposed.title,
        body: "",
        path: "actio:one",
        frontmatter: { task: "one", project: "Cc", kind: "実装", created: "" },
      }));
      const submitKaizen = vi.fn(async () => ({ state: "submitted" }));
      const kaizenTarget = vi.fn(async () => "codex");
      const cloud: KaizenCloud = {
        authorize: vi.fn(),
        runtime: {
          kaizenTarget,
          submitKaizen,
          collect: vi.fn(),
          attemptJournal: vi.fn(),
        },
      };
      const post = vi.fn().mockResolvedValueOnce(false).mockResolvedValue(true);
      const card = vi.fn();
      const warn = vi.fn();

      const runtime = createKaizenRuntime({
        store,
        instruction: async (id) => instructions.record(id),
        cloud: () => cloud,
        enabled: (name) => name === job,
        ports: {
          ...createKaizenCloudPorts({
            cloud: () => cloud,
            tasks: { create: createTask },
            store,
            now: Date.now,
            repositoryKey: async (path) => path,
          }),
          projects: () => new Map([["Cc", "/cc"], ["Li", "/li"]]),
          propose: (input) => launchProposals.createOrFind(input),
          syncCards,
          card,
        },
        post,
        now: Date.now,
        warn,
      });

      const stop = runtime.start();
      try {
        await vi.advanceTimersByTimeAsync(0);
        await runtime.waitForIdle();
        await vi.advanceTimersByTimeAsync(60_000);
        await runtime.waitForIdle();

        // クラウド投入・タスク自動作成・エージェント起動はいずれも一切起きない
        expect(warn).not.toHaveBeenCalled();
        expect(createTask).not.toHaveBeenCalled();
        expect(kaizenTarget).not.toHaveBeenCalled();
        expect(submitKaizen).not.toHaveBeenCalled();
        expect(spawns).toHaveLength(0);
        expect(card).not.toHaveBeenCalled();
        expect(post).toHaveBeenCalledTimes(2);

        // launch_proposals に pending の kaizen-fix 提案が 1 件作成される
        const proposals = await launchProposals.list({ kind: "kaizen-fix" });
        expect(proposals).toHaveLength(1);
        expect(proposals[0]).toMatchObject({
          kind: "kaizen-fix",
          state: "pending",
          project: "Cc",
          title: proposed.title,
          body: proposed.instruction,
          origin_ref: trusted.id,
          issuer: "dots",
        });

        // control_cards に kaizen-proposal カードが 1 件投影される
        const openCards = await cardsRepo.listOpen();
        expect(openCards).toHaveLength(1);
        expect(openCards[0]).toMatchObject({
          source_kind: "kaizen-proposal",
          source_key: proposals[0]!.source_key,
          project: "Cc",
          summary: proposed.title,
          state: "open",
        });

        // 持ち主が承認 (run) すると 1 回だけ起動し、起点 self / 券 card-approval になりカードが閉じる
        const ran = await launchProposals.run(proposals[0]!.id, {
          stages: ["implement"],
          commander: "claude",
          issuedBy: "owner",
          evidence: "admin-token",
        });
        expect(ran.launched).toBe(true);
        expect(ran.launchOrigin).toBe("self");
        expect(spawns).toHaveLength(1);
        expect(spawns[0]!.origin).toBe("self");
        const ticket = await ownerTickets.findById(ran.proposal.ticket_id!);
        expect(ticket?.issued_via).toBe("card-approval");
        expect(await cardsRepo.listOpen()).toHaveLength(0);
      } finally {
        stop();
        await runtime.waitForIdle();
        db.close();
        vi.useRealTimers();
      }
    },
  );

  it.each([true, false])(
    "posts the dependency findings without cloud submission when enabled=%s or report-only",
    async (withProposal) => {
      vi.useFakeTimers();
      const db = makeTestDb();
      const port = testDbPort(db);
      const store = createKaizenStore(port);
      const instructions = new InstructionService({ store: new SqliteAgentInstructionStore(port) });
      const job = "deps-sweep-daily";
      const key = `cron:${job}:trusted`;
      const { id } = await instructions.registerOnce(
        {
          dedupeKey: key,
          params: { job, dedupe_key: key, data: { repos: [{ code: "Cc" }] } },
          type: "run_task",
          agent: "dots",
          title: "日次依存関係点検",
          body: "Review",
        },
        { onRegistered: (tx, instructionId) => store.track(tx, instructionId) },
      );
      const proposal = {
        kind: "cloud_fix",
        title: "example を更新",
        reason: "修正版あり",
        target_repo: "Cc",
        instruction: "example を 1.2.3 から 1.2.4 に更新",
      };
      await instructions.recordResult(id, {
        agent: "dots",
        status: "done",
        summary: "点検完了",
        detail: { items: ["example 1.2.3 を確認"], ...(withProposal ? { proposals: [proposal] } : {}) },
      });
      const post = vi.fn(async () => true);
      const propose = vi.fn(async () => ({ proposal: { id: "lp_1", state: "pending" }, created: true }));
      const submit = vi.fn();
      const target = vi.fn();
      const runtime = createKaizenRuntime({
        store,
        instruction: async (instructionId) => instructions.record(instructionId),
        cloud: () => undefined,
        enabled: () => false,
        ports: {
          projects: () => new Map([["Cc", "/cc"]]),
          propose,
          card: vi.fn(),
          target,
          submit,
        },
        post,
        now: Date.now,
        warn: vi.fn(),
      });
      const stop = runtime.start();
      try {
        await vi.advanceTimersByTimeAsync(120_000);
        expect(target).not.toHaveBeenCalled();
        expect(submit).not.toHaveBeenCalled();
        expect(propose).toHaveBeenCalledTimes(withProposal ? 1 : 0);
        expect(post).toHaveBeenCalledExactlyOnceWith(expect.stringContaining("example 1.2.3 を確認"));
      } finally {
        stop();
        await runtime.waitForIdle();
        db.close();
        vi.useRealTimers();
      }
    },
  );
});
