import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { parseHumanCommandRequests } from "../discord/human-command-marker.js";
import { LaunchProposalsRepository } from "../launch-proposals/repository.js";
import { LaunchProposalsService } from "../launch-proposals/service.js";
import { syncControlCards } from "./card-sync.js";
import { createHumanCommandCards } from "./human-command-cards.js";
import { ControlCardsRepository } from "./repository.js";
import { ControlCardsService } from "./service.js";
import { createCardSources } from "./sources.js";

const NOW = 1_800_000_000_000;
const log = { info: () => {}, warn: () => {} };

describe("起動の提案 (launch_proposals) と管制カードの統合 (CC-V5-INV-02 / 03)", () => {
  it("受け入れ条件 6: 提案 3 種をカードへ投影して非 pending で閉じつつ、提案行なしの従来 kaizen-proposal カードは同期で閉じず「済み」で閉じられる", async () => {
    const db = makeTestDb();
    const port = testDbPort(db);
    const cardsRepo = new ControlCardsRepository(port);
    const proposalsRepo = new LaunchProposalsRepository(port);
    let seq = 0;

    const humanCommands = createHumanCommandCards({
      repo: cardsRepo,
      parse: parseHumanCommandRequests,
      now: () => NOW,
      id: () => `card-${++seq}`,
      projectOf: () => "Cc",
      webUrl: (path) => `http://cc${path}`,
      log,
    });
    const cardsService = new ControlCardsService(
      cardsRepo,
      humanCommands,
      () => NOW,
      async (sourceKey) => (await proposalsRepo.findBySourceKey(sourceKey)) !== null,
    );
    const sources = createCardSources(port, {
      projectOf: () => "Cc",
      webUrl: (path) => `http://cc${path}`,
      activeSessions: async () => [],
    });
    const syncOnce = () =>
      syncControlCards({
        repo: cardsRepo,
        sources,
        sessionEnded: () => false,
        now: () => NOW,
        id: () => `card-${++seq}`,
        log,
      });

    const proposalsService = new LaunchProposalsService({
      store: proposalsRepo,
      launchPort: {
        async issueAndConsumeTicket(input) {
          return { ticketId: `ot_${input.proposalId}`, created: true };
        },
        async launchCommanderWithTicket() {
          return { ok: true, launchedSessionId: "sess-1", spawnId: "sp-1", launchOrigin: "self", replayed: false };
        },
      },
      now: () => NOW,
      onProposalSettled: async () => {
        await syncOnce();
      },
    });

    // 1. 提案行を持たない従来の kaizen-proposal カードを作る
    const legacyKaizen = await cardsService.openKaizenJudgment({
      key: "legacy-kaizen-1",
      project: "Concordia",
      summary: "従来のカイゼン判断",
    });

    // 2. launch_proposals の 3 種類を pending で作る
    const pOwner = (await proposalsService.createOrFind({
      kind: "owner-task",
      sourceKey: "prop-owner-1",
      project: "Concordia",
      title: "本人のタスク",
      body: "本文",
    })).proposal;
    const pKaizen = (await proposalsService.createOrFind({
      kind: "kaizen-fix",
      sourceKey: "prop-kaizen-1",
      project: "Concordia",
      title: "新しいカイゼン提案",
      body: "本文",
    })).proposal;
    const pAgent = (await proposalsService.createOrFind({
      kind: "agent-request",
      sourceKey: "prop-agent-1",
      project: "Concordia",
      title: "出し手の依頼",
      body: "本文",
      issuer: "dots",
    })).proposal;

    await syncOnce();

    const openAfterSync = await cardsRepo.listOpen();
    expect(openAfterSync.map((c) => `${c.source_kind}:${c.source_key}`).sort()).toEqual([
      "agent-proposal:prop-agent-1",
      "kaizen-proposal:legacy-kaizen-1",
      "kaizen-proposal:prop-kaizen-1",
      "owner-task:prop-owner-1",
    ]);

    // 提案行を持つ 3 種類のカードは markDone では閉じられない (実装カード側で解決する)
    for (const key of ["prop-owner-1", "prop-kaizen-1", "prop-agent-1"]) {
      const card = openAfterSync.find((c) => c.source_key === key)!;
      expect(await cardsService.markDone(card.id, "owner")).toEqual({ kind: "not_owned" });
    }

    // 3. 提案が pending を抜ける (run / dismiss / expire) と対応カードが同期で閉じる
    await proposalsService.run(pOwner.id, { stages: ["implement"], commander: "claude" });
    await proposalsService.dismiss(pKaizen.id, "不要");
    await proposalsService.expirePending(NOW + 8 * 24 * 60 * 60 * 1000);

    const remainingOpen = await cardsRepo.listOpen();
    expect(remainingOpen.map((c) => `${c.source_kind}:${c.source_key}`)).toEqual([
      "kaizen-proposal:legacy-kaizen-1",
    ]);

    // 4. 従来の提案行なし kaizen-proposal カードは同期で閉じられず、今までどおり「済み」で閉じられる
    const doneResult = await cardsService.markDone(legacyKaizen.id, "owner");
    expect(doneResult).toMatchObject({ kind: "updated", card: { id: legacyKaizen.id, state: "closed" } });
    expect(await cardsRepo.listOpen()).toHaveLength(0);
  });
});
