import { mkdtempSync, rmSync } from "node:fs";
import { writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import {
  _resetPendingDelegationSpawns,
  claimPendingDelegationSpawn,
} from "../control/pending-delegation-spawns.js";
import type { SpawnRequest, SpawnResult } from "../control/spawner.js";
import { OwnerTicketsRepo } from "../db/owner-tickets-repo.js";
import { OwnerTicketService } from "../personal-contract/owner-ticket-service.js";
import type {
  IssueProposalTicketInput,
  LaunchCommanderInput,
  ProposalLaunchPort,
} from "./launch-port.js";
import { OwnerTicketLaunchAdapter } from "./owner-ticket-launch-adapter.js";
import {
  InvalidLaunchProposalInputError,
  LaunchProposalStateConflictError,
} from "./proposal-domain.js";
import { LaunchProposalsRepository } from "./repository.js";
import { LaunchProposalsService } from "./service.js";

const tempDirs: string[] = [];

afterEach(() => {
  _resetPendingDelegationSpawns();
  while (tempDirs.length > 0) {
    rmSync(tempDirs.pop()!, { recursive: true, force: true });
  }
});

function makeTempDir(): string {
  const dir = mkdtempSync(join(tmpdir(), "cc-launch-proposals-"));
  tempDirs.push(dir);
  return dir;
}

describe("LaunchProposalsService (単一の口 ProposalLaunchPort・冪等性・失敗・期限)", () => {
  it("受け入れ条件 3 & 6: ProposalLaunchPort の差し替えだけで動作し、逐次・同時の 2 回押しでも起動は 1 回だけ", async () => {
    const db = makeTestDb();
    const repo = new LaunchProposalsRepository(testDbPort(db));
    const issuedInputs: IssueProposalTicketInput[] = [];
    const launchInputs: LaunchCommanderInput[] = [];
    let settledCount = 0;

    let releaseLaunch!: () => void;
    const launchBarrier = new Promise<void>((resolve) => {
      releaseLaunch = resolve;
    });

    const fakePort: ProposalLaunchPort = {
      async issueAndConsumeTicket(input) {
        issuedInputs.push(input);
        return { ticketId: `ot_fake_${issuedInputs.length}`, created: true };
      },
      async launchCommanderWithTicket(input) {
        launchInputs.push(input);
        await launchBarrier;
        return {
          ok: true,
          launchedSessionId: "sess-fake-1",
          spawnId: "spawn-fake-1",
          launchOrigin: "self",
          replayed: false,
        };
      },
    };

    const service = new LaunchProposalsService({
      store: repo,
      launchPort: fakePort,
      now: () => 1_700_000_000_000,
      onProposalSettled: () => {
        settledCount += 1;
      },
    });

    const { proposal } = await service.createOrFind({
      kind: "agent-request",
      sourceKey: "agent-req-1",
      project: "Concordia",
      title: "機能改善",
      body: "詳細内容",
      issuer: "dots",
    });

    // 同時実行 2 本
    const p1 = service.run(proposal.id, {
      stages: ["implement", "refute"],
      commander: "neon",
      note: "慎重に",
    });
    const p2 = service.run(proposal.id, {
      stages: ["implement", "refute"],
      commander: "neon",
      note: "慎重に",
    });
    releaseLaunch();
    const [r1, r2] = await Promise.all([p1, p2]);

    expect(r1.launched).toBe(true);
    expect(r1.replayed).toBe(false);
    expect(r1.launchOrigin).toBe("self");
    expect(r1.proposal.state).toBe("launched");
    expect(r1.proposal.ticket_id).toBe("ot_fake_1");
    expect(r1.proposal.selected_stages).toEqual(["implement", "refute"]);
    expect(r1.proposal.selected_commander).toBe("neon");

    expect(r2.launched).toBe(true);
    expect(r2.replayed).toBe(true);
    expect(r2.proposal.id).toBe(r1.proposal.id);

    // 逐次の 3 回目も起動しない
    const r3 = await service.run(proposal.id, {
      stages: ["design"],
      commander: "claude",
    });
    expect(r3.launched).toBe(true);
    expect(r3.replayed).toBe(true);
    expect(r3.proposal.ticket_id).toBe("ot_fake_1");

    expect(issuedInputs).toHaveLength(1);
    expect(launchInputs).toHaveLength(1);
    expect(launchInputs[0]!.prompt).toContain("### 設計: やらない");
    expect(launchInputs[0]!.prompt).toContain("### 反証: 実施する");
    expect(settledCount).toBe(1);
  });

  it("受け入れ条件 4: 起動失敗で launch_failed と理由を保存し、黙って pending に戻さない (新しい request_id での再実行のみ新券を発行)", async () => {
    const db = makeTestDb();
    const port = testDbPort(db);
    const repo = new LaunchProposalsRepository(port);
    const ownerTickets = new OwnerTicketService(new OwnerTicketsRepo(port));
    const dir = makeTempDir();
    let shouldFail = true;
    const spawnCalls: SpawnRequest[] = [];

    const adapter = new OwnerTicketLaunchAdapter({
      ownerTickets,
      resolveProjectCwd: () => dir,
      writePrompt: async (text) => {
        const p = join(dir, `prompt-${spawnCalls.length}.md`);
        await writeFile(p, text, "utf8");
        return p;
      },
      spawn: async (req): Promise<SpawnResult> => {
        spawnCalls.push(req);
        if (shouldFail) return { ok: false, error: "wt.exe spawn failed" };
        return { ok: true, pid: 1234, command: ["lictor", req.provider] };
      },
    });

    const service = new LaunchProposalsService({ store: repo, launchPort: adapter });
    const { proposal } = await service.createOrFind({
      kind: "kaizen-fix",
      sourceKey: "kaizen-fail-1",
      project: "Concordia",
      title: "失敗テスト",
      body: "詳細",
    });

    const failed = await service.run(proposal.id, {
      stages: ["design", "implement"],
      commander: "claude",
      requestId: "req-fail-1",
    });
    expect(failed.launched).toBe(false);
    expect(failed.error).toBe("wt.exe spawn failed");
    expect(failed.proposal.state).toBe("launch_failed");
    expect(failed.proposal.launch_error).toBe("wt.exe spawn failed");
    expect(failed.proposal.ticket_id).toBeTruthy();

    // DB 上も launch_failed のままで pending に戻っていない
    const storedAfterFail = await repo.findById(proposal.id);
    expect(storedAfterFail?.state).toBe("launch_failed");
    expect(storedAfterFail?.launch_error).toBe("wt.exe spawn failed");

    // 同じ request_id で再送しても失敗券で再起動しない
    const replayedFail = await service.run(proposal.id, {
      stages: ["design", "implement"],
      commander: "claude",
      requestId: "req-fail-1",
    });
    expect(replayedFail.launched).toBe(false);
    expect(replayedFail.replayed).toBe(true);
    expect(spawnCalls).toHaveLength(1);

    // 新しい request_id でのやり直しは新しい券を発行して起動する
    shouldFail = false;
    const retried = await service.run(proposal.id, {
      stages: ["design", "implement"],
      commander: "neon",
      requestId: "req-retry-2",
    });
    expect(retried.launched).toBe(true);
    expect(retried.proposal.state).toBe("launched");
    expect(retried.proposal.launch_error).toBeNull();
    expect(retried.proposal.ticket_id).not.toBe(failed.proposal.ticket_id);
    expect(spawnCalls).toHaveLength(2);
    expect(spawnCalls[1]).toMatchObject({
      provider: "agy",
      args: ["--model", "gemini-4-neon"],
      origin: "self",
    });
    // pending spawn に launch_origin=self・ownerTicketId・launchProposalId が残っている
    const claimed = claimPendingDelegationSpawn(dir, Date.now(), retried.spawnId);
    expect(claimed).toMatchObject({
      launchOrigin: "self",
      ownerTicketId: retried.proposal.ticket_id,
      launchProposalId: proposal.id,
    });
  });

  it("dismiss と expirePending の遷移、および非 pending に対する 409 相当の競合拒否", async () => {
    const db = makeTestDb();
    const repo = new LaunchProposalsRepository(testDbPort(db));
    let now = 1_700_000_000_000;
    const fakePort: ProposalLaunchPort = {
      issueAndConsumeTicket: vi.fn(),
      launchCommanderWithTicket: vi.fn(),
    };
    const service = new LaunchProposalsService({
      store: repo,
      launchPort: fakePort,
      now: () => now,
      expireDays: () => 7,
    });

    const pDismiss = (await service.createOrFind({
      kind: "owner-task",
      sourceKey: "s-dismiss",
      title: "見送り対象",
      body: "本文",
    })).proposal;
    const pExpire = (await service.createOrFind({
      kind: "kaizen-fix",
      sourceKey: "s-expire",
      title: "期限切れ対象",
      body: "本文",
    })).proposal;

    const dismissed = await service.dismiss(pDismiss.id, "今はやらない");
    expect(dismissed.state).toBe("dismissed");
    expect(dismissed.dismiss_reason).toBe("今はやらない");

    await expect(service.dismiss(pDismiss.id)).rejects.toThrow(LaunchProposalStateConflictError);
    await expect(service.run(pDismiss.id, { stages: ["design"], commander: "claude" })).rejects.toThrow(
      LaunchProposalStateConflictError,
    );

    // 7 日未満は期限切れにならない
    now += 6 * 24 * 60 * 60 * 1000;
    expect(await service.expirePending()).toBe(0);
    expect((await repo.findById(pExpire.id))?.state).toBe("pending");

    // 7 日経過で expired になる
    now += 24 * 60 * 60 * 1000;
    expect(await service.expirePending()).toBe(1);
    expect((await repo.findById(pExpire.id))?.state).toBe("expired");
    await expect(service.run(pExpire.id, { stages: ["design"], commander: "claude" })).rejects.toThrow(
      LaunchProposalStateConflictError,
    );
    await expect(service.run(pExpire.id, { stages: [], commander: "claude" })).rejects.toThrow(
      InvalidLaunchProposalInputError,
    );
  });
});
