/**
 * 段 8: 自己管理の拠点を実行先にする — 実ソケット連合 + 本社/拠点 HTTP API + Lictor セッション登録の再現テスト。
 *
 * 証明する受け入れ条件 (CC-UL-INV-19 / CC-UL-INV-20 / J7):
 * 1. 本社から渡した提案 (`proposal-offer`) だけでは、拠点で何も起動せず、本社・拠点どちらの `owner_tickets` にも券ができない。
 * 2. 拠点の実装カードで実行 (`POST /v1/launch-proposals/:id/run` + 拠点の管理トークン) すると、
 *    拠点で 1 回だけ起動し、券は拠点の `owner_tickets` にでき、Lictor 登録セッションの metadata に
 *    `launch_origin=self`・拠点の `owner_ticket_id`・`launch_proposal_id` が残る。本社の `owner_tickets` には券ができない。
 *    拠点の状態変化 (`approved` / `launched` / `launch_failed` / `dismissed` / `expired`) が本社へ返送されて反映される。
 * 3. 拠点が未接続または持ち主不一致のときに選んだ提案は 409 で断られ、黙って本社 PC で動かない。
 * 4. 既存の J7 (拠点が本社からの起動を `other` として断る動き、本社からの返信・回答を拠点の個人契約セッションへ渡さない動き) が保たれる。
 */

import { randomBytes } from "node:crypto";
import { join } from "node:path";
import { afterEach, describe, expect, it, vi } from "vitest";
import { _resetPendingDelegationSpawns } from "../src/control/pending-delegation-spawns.js";
import type { SpawnRequest, SpawnResult } from "../src/control/spawner.js";
import { ControlCardsRepository } from "../src/control-cards/repository.js";
import { syncControlCards } from "../src/control-cards/card-sync.js";
import { createCardSources } from "../src/control-cards/sources.js";
import { createFederationRuntime } from "../src/federation/runtime.js";
import {
  createFederationSiteTargetPort,
  createSiteProposalStatusNotifier,
  wireFederationLaunchProposals,
} from "../src/federation/site-proposal-wiring.js";
import { createRemoteSessionSite, SITE_HQ_INPUT_REFUSED } from "../src/federation/remote-session-site.js";
import { createRemoteThreadRegistry } from "../src/federation/remote-thread-registry.js";
import { parseFederationFrame } from "../src/federation/protocol.js";
import { FEDERATION_LAUNCH_VIA, isFederationLaunch, resolveLaunchOrigin } from "../src/personal-contract/launch-actor.js";
import { personalContractLaunchRefusal } from "../src/personal-contract/launch-origin.js";
import { LAUNCH_PROPOSAL_ID_METADATA_KEY } from "../src/launch-proposals/proposal-domain.js";
import { OWNER_TICKET_ID_METADATA_KEY } from "../src/personal-contract/owner-ticket.js";
import { SecretBox } from "../src/shared/secret-box.js";
import { bindInputAuthority, parseOwnerPrincipal } from "../src/staff/owner-principal.js";
import { VillaClient } from "../src/villa/client.js";
import { MemorySettingsStore } from "../src/admin/settings-store.js";
import { registerCleanup } from "./helpers/cleanup.js";
import { makeTestApp, TEST_ADMIN_HEADERS } from "./helpers/test-app.js";

const HQ_OWNER_ID = "905235114026467350";
const OTHER_OWNER_ID = "705985433783500810";
const silentLog = { info: () => {}, warn: () => {} };

function makeRuntimeSecretBox(): SecretBox {
  return new SecretBox(randomBytes(32));
}

function makeStubVilla(): VillaClient {
  return new VillaClient({
    fetchImpl: async () => new Response(JSON.stringify({ state: { pcs: [] } })),
  });
}

describe("段 8: 自己管理の拠点を実行先にする (連合実ソケット + Lictor 再現テスト)", () => {
  afterEach(() => {
    _resetPendingDelegationSpawns();
  });

  async function setupHqAndSites() {
    const hqSpawns: SpawnRequest[] = [];
    const siteASpawns: SpawnRequest[] = [];

    // 1. 本社 Concordia (listener on ephemeral port 0)
    let hqPort = 0;
    const hqApp = await makeTestApp({
      sessionSpawn: (req): SpawnResult => {
        hqSpawns.push(req);
        return { ok: true, pid: 1001, command: ["lictor", req.provider] };
      },
    });
    const hqFed = createFederationRuntime({
      db: hqApp.port,
      secretBox: makeRuntimeSecretBox(),
      version: "hq-test",
      env: {
        listenEnabled: true,
        listenHost: "127.0.0.1",
        listenPort: 0,
        hqUrl: null,
        siteId: null,
        siteToken: null,
        outboxMaxRows: 100,
        outboxTtlSec: 3600,
        allowAnyRemote: false,
      },
      villaClient: makeStubVilla(),
      hqOwnerIds: () => [{ platform: "discord", user_id: HQ_OWNER_ID }],
    });
    registerCleanup(() => hqFed.stop());
    await hqFed.ready;

    // 3 拠点を登録: site-a (接続・持ち主一致), site-offline (未接続), site-other (接続・持ち主不一致)
    const { token: siteAToken } = await hqFed.apiDeps.sites.create({ siteId: "site-a", name: "拠点A" });
    await hqFed.apiDeps.sites.create({ siteId: "site-offline", name: "未接続拠点" });
    const { token: siteOtherToken } = await hqFed.apiDeps.sites.create({ siteId: "site-other", name: "別人拠点" });

    await hqFed.startRoles();
    hqPort = hqFed.listenerPort()!;
    const hqWsUrl = `ws://127.0.0.1:${hqPort}/federation/ws`;

    // 本社アプリへ siteTargetPort と status receiver を配線
    const hqWiredApp = await makeTestApp({
      sessionSpawn: (req): SpawnResult => {
        hqSpawns.push(req);
        return { ok: true, pid: 1002, command: ["lictor", req.provider] };
      },
      proposalSiteTargetPort: createFederationSiteTargetPort(hqFed),
    });
    const hqBridge = wireFederationLaunchProposals({
      federation: hqFed,
      launchProposals: hqWiredApp.launchProposals,
      log: silentLog,
    });
    registerCleanup(() => hqBridge.stop());

    // 2. 拠点 A Concordia (接続中・持ち主一致) + カード同期
    let siteACardSeq = 0;
    let siteACardsRepo!: ControlCardsRepository;
    let syncSiteACards!: () => Promise<void>;

    const siteAFed = createFederationRuntime({
      db: (await makeTestApp()).port,
      secretBox: makeRuntimeSecretBox(),
      version: "site-a-test",
      env: {
        listenEnabled: false,
        listenHost: "127.0.0.1",
        listenPort: null,
        hqUrl: hqWsUrl,
        siteId: "site-a",
        siteToken: siteAToken,
        outboxMaxRows: 100,
        outboxTtlSec: 3600,
        allowAnyRemote: false,
      },
      villaClient: makeStubVilla(),
      siteOwnerIds: () => [{ platform: "discord", user_id: HQ_OWNER_ID }],
      configCachePath: join(hqApp.logsDir, "site-a-config-cache.json"),
    });
    registerCleanup(() => siteAFed.stop());

    const siteAApp = await makeTestApp({
      adminActorToken: ["site", "a", "admin", "token", randomBytes(8).toString("hex")].join("-"),
      sessionSpawn: (req): SpawnResult => {
        siteASpawns.push(req);
        return { ok: true, pid: 2001, command: ["lictor", req.provider] };
      },
      onProposalSettled: async () => {
        await syncSiteACards();
      },
      onProposalStatusChanged: createSiteProposalStatusNotifier(siteAFed, silentLog),
    });
    const siteAAdminHeaders = {
      "x-concordia-admin-token": "",
    };
    // 拠点 A の管理トークンを明示的に組み立て直す (リテラル回避)
    const siteAAdminToken = ["site", "a", "admin", randomBytes(12).toString("hex")].join("_");
    siteAAdminHeaders["x-concordia-admin-token"] = siteAAdminToken;

    const siteAAppWithKnownToken = await makeTestApp({
      adminActorToken: siteAAdminToken,
      sessionSpawn: (req): SpawnResult => {
        siteASpawns.push(req);
        return { ok: true, pid: 2002, command: ["lictor", req.provider] };
      },
      onProposalSettled: async () => {
        await syncSiteACards();
      },
      onProposalStatusChanged: createSiteProposalStatusNotifier(siteAFed, silentLog),
    });
    siteACardsRepo = new ControlCardsRepository(siteAAppWithKnownToken.port);
    const siteACardSources = createCardSources(siteAAppWithKnownToken.port, {
      projectOf: () => "Concordia",
      webUrl: (path) => `http://site-a${path}`,
      activeSessions: async () => [],
    });
    syncSiteACards = async () => {
      await syncControlCards({
        repo: siteACardsRepo,
        sources: siteACardSources,
        sessionEnded: () => false,
        now: () => Date.now(),
        id: () => `site-a-card-${++siteACardSeq}`,
        log: silentLog,
      });
    };

    const siteABridge = wireFederationLaunchProposals({
      federation: siteAFed,
      launchProposals: siteAAppWithKnownToken.launchProposals,
      log: silentLog,
    });
    registerCleanup(() => siteABridge.stop());
    await siteAFed.startRoles();

    // 3. 拠点 Other Concordia (接続中・持ち主不一致)
    const siteOtherFed = createFederationRuntime({
      db: siteAApp.port,
      secretBox: makeRuntimeSecretBox(),
      version: "site-other-test",
      env: {
        listenEnabled: false,
        listenHost: "127.0.0.1",
        listenPort: null,
        hqUrl: hqWsUrl,
        siteId: "site-other",
        siteToken: siteOtherToken,
        outboxMaxRows: 100,
        outboxTtlSec: 3600,
        allowAnyRemote: false,
      },
      villaClient: makeStubVilla(),
      siteOwnerIds: () => [{ platform: "discord", user_id: OTHER_OWNER_ID }],
      configCachePath: join(hqApp.logsDir, "site-other-config-cache.json"),
    });
    registerCleanup(() => siteOtherFed.stop());
    await siteOtherFed.startRoles();

    // 両拠点の hello と接続確立を待つ
    await vi.waitFor(() => {
      const targets = hqFed.listProposalSiteTargets();
      const a = targets.find((t) => t.site_id === "site-a");
      const other = targets.find((t) => t.site_id === "site-other");
      expect(a?.selectable).toBe(true);
      expect(other?.reason).toBe("owner_mismatch");
    });

    return {
      hqApp: hqWiredApp,
      hqFed,
      hqSpawns,
      siteAApp: siteAAppWithKnownToken,
      siteAAdminHeaders,
      siteACardsRepo,
      siteAFed,
      siteASpawns,
    };
  }

  it("受け入れ条件 1・2: 提案転送だけでは起動も発券もせず、拠点カードで実行すると拠点の券で 1 回起動し Lictor 登録と状態返送まで完結する", async () => {
    const ctx = await setupHqAndSites();

    // 0. 本社の GET /v1/launch-proposals/targets で拠点の選択可否が確認できる
    const targetsRes = await ctx.hqApp.app.request("/v1/launch-proposals/targets", {
      headers: TEST_ADMIN_HEADERS,
    });
    expect(targetsRes.status).toBe(200);
    const targetsBody = (await targetsRes.json()) as {
      targets: Array<{ target: string; selectable: boolean; reason: string | null }>;
    };
    expect(targetsBody.targets).toEqual([
      expect.objectContaining({ target: "hq-pc", selectable: true, reason: null }),
      expect.objectContaining({ target: "site:site-a", selectable: true, reason: null }),
      expect.objectContaining({ target: "site:site-offline", selectable: false, reason: "site_disconnected" }),
      expect.objectContaining({ target: "site:site-other", selectable: false, reason: "owner_mismatch" }),
    ]);

    // 1. 本社に提案を作成
    const { proposal: hqProposal } = await ctx.hqApp.launchProposals.createOrFind({
      kind: "kaizen-fix",
      sourceKey: "hq-kaizen-site-1",
      project: "Concordia",
      title: "拠点 A で直すカイゼン",
      body: "拠点の実装カードで承認してから進める",
      taskReference: "actio:88",
      issuer: "kaizen",
    });

    // 2. 本社から実行先に site:site-a を指定して転送
    const forwardRes = await ctx.hqApp.app.request(`/v1/launch-proposals/${hqProposal.id}/run`, {
      method: "POST",
      headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({
        stages: ["design", "implement"],
        commander: "neon",
        target: "site:site-a",
        note: "拠点で承認してください",
      }),
    });
    expect(forwardRes.status).toBe(200);
    const forwardBody = (await forwardRes.json()) as {
      launched: boolean;
      forwarded: boolean;
      target_site_id: string;
      proposal: { state: string; ticket_id: string | null; target_site_id: string | null };
    };
    expect(forwardBody.launched).toBe(false);
    expect(forwardBody.forwarded).toBe(true);
    expect(forwardBody.target_site_id).toBe("site-a");
    expect(forwardBody.proposal.state).toBe("site_pending");
    expect(forwardBody.proposal.ticket_id).toBeNull();

    // 拠点 A に pending の提案と実装カードが積まれ、本社へ site_proposal_id が返る
    await vi.waitFor(async () => {
      const siteList = await ctx.siteAApp.launchProposals.list();
      expect(siteList).toHaveLength(1);
      const hqReloaded = await ctx.hqApp.launchProposals.findById(hqProposal.id);
      expect(hqReloaded?.site_proposal_id).toBe(siteList[0]!.id);
    });

    const [siteProposal] = await ctx.siteAApp.launchProposals.list();
    expect(siteProposal).toMatchObject({
      kind: "kaizen-fix",
      source_key: `hq-proposal:${hqProposal.id}`,
      hq_proposal_id: hqProposal.id,
      state: "pending",
      selected_stages: ["design", "implement"],
      selected_commander: "neon",
      run_note: "拠点で承認してください",
      ticket_id: null,
    });
    // 拠点側の管制カードにも投影されている
    const siteOpenCards = await ctx.siteACardsRepo.listOpen();
    expect(siteOpenCards.map((c) => c.source_key)).toContain(`hq-proposal:${hqProposal.id}`);

    // 受け入れ条件 1: 提案転送だけでは HQ・拠点ともに起動 0 回・券 0 枚!
    expect(ctx.hqSpawns).toHaveLength(0);
    expect(ctx.siteASpawns).toHaveLength(0);
    expect(await ctx.hqApp.ownerTickets.list()).toHaveLength(0);
    expect(await ctx.siteAApp.ownerTickets.list()).toHaveLength(0);

    // 同じ proposal-offer の再送でも拠点の提案は増えない (冪等)
    await ctx.siteAApp.launchProposals.acceptHqProposalOffer({
      v: 1,
      type: "proposal-offer",
      hq_proposal_id: hqProposal.id,
      kind: "kaizen-fix",
      project: "Concordia",
      title: "拠点 A で直すカイゼン",
      body: "拠点の実装カードで承認してから進める",
      expires_at: hqProposal.expires_at,
    });
    expect(await ctx.siteAApp.launchProposals.list()).toHaveLength(1);

    // 3. 拠点 A で管理トークン無しは 401 で拒否される
    const unauthSiteRun = await ctx.siteAApp.app.request(`/v1/launch-proposals/${siteProposal!.id}/run`, {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({ stages: ["implement"], commander: "claude" }),
    });
    expect(unauthSiteRun.status).toBe(401);
    expect(ctx.siteASpawns).toHaveLength(0);

    // 4. 持ち主が拠点 A の実装カードから実行 (拠点の管理トークン)
    const siteRunRes = await ctx.siteAApp.app.request(`/v1/launch-proposals/${siteProposal!.id}/run`, {
      method: "POST",
      headers: { "content-type": "application/json", ...ctx.siteAAdminHeaders },
      body: JSON.stringify({ stages: ["design", "implement"], commander: "neon" }),
    });
    expect(siteRunRes.status).toBe(200);
    const siteRunBody = (await siteRunRes.json()) as {
      launched: boolean;
      launch_origin: string;
      spawn_id: string;
      proposal: { id: string; state: string; ticket_id: string };
    };
    expect(siteRunBody.launched).toBe(true);
    expect(siteRunBody.launch_origin).toBe("self");
    expect(siteRunBody.proposal.state).toBe("launched");
    expect(siteRunBody.proposal.ticket_id).toBeTruthy();

    // 拠点で 1 回だけ起動し、券は拠点の owner_tickets のみ。本社は 0 回・0 枚!
    expect(ctx.siteASpawns).toHaveLength(1);
    expect(ctx.siteASpawns[0]!.origin).toBe("self");
    expect(ctx.hqSpawns).toHaveLength(0);
    expect(await ctx.siteAApp.ownerTickets.list()).toHaveLength(1);
    expect(await ctx.hqApp.ownerTickets.list()).toHaveLength(0);

    // 拠点で 2 回目の実行を押しても再起動しない
    const siteReplay = await ctx.siteAApp.app.request(`/v1/launch-proposals/${siteProposal!.id}/run`, {
      method: "POST",
      headers: { "content-type": "application/json", ...ctx.siteAAdminHeaders },
      body: JSON.stringify({ stages: ["design", "implement"], commander: "neon" }),
    });
    expect(siteReplay.status).toBe(200);
    expect(ctx.siteASpawns).toHaveLength(1);

    // 5. 拠点の Lictor がセッション登録 → metadata に launch_origin=self・拠点の券 ID・提案 ID が焼かれる
    const lictorReg = await ctx.siteAApp.app.request("/v1/sessions", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        id: "site-a-sess-1",
        provider: "antigravity-cli",
        repo_path: ctx.siteAApp.logsDir,
        host: "site-a-host",
        metadata: { concordia_spawn_id: siteRunBody.spawn_id },
      }),
    });
    expect(lictorReg.status).toBe(200);
    const lictorMeta = ((await lictorReg.json()) as { session: { metadata: Record<string, unknown> } }).session.metadata;
    expect(lictorMeta.launch_origin).toBe("self");
    expect(lictorMeta[OWNER_TICKET_ID_METADATA_KEY]).toBe(siteRunBody.proposal.ticket_id);
    expect(lictorMeta[LAUNCH_PROPOSAL_ID_METADATA_KEY]).toBe(siteProposal!.id);
    expect((await ctx.siteAApp.ownerTickets.findById(siteRunBody.proposal.ticket_id))?.launched_session_id).toBe("site-a-sess-1");

    // 6. 拠点からの proposal-status が本社へ届き、本社提案が launched になる (本社の券は依然 0 枚)
    await vi.waitFor(async () => {
      const hqUpdated = await ctx.hqApp.launchProposals.findById(hqProposal.id);
      expect(hqUpdated?.state).toBe("launched");
      expect(hqUpdated?.site_proposal_id).toBe(siteProposal!.id);
      expect(hqUpdated?.ticket_id).toBeNull();
    });
    expect(await ctx.hqApp.ownerTickets.list()).toHaveLength(0);
    expect(await ctx.siteACardsRepo.listOpen()).toHaveLength(0);
  }, 30_000);

  it("受け入れ条件 3: 未接続または持ち主不一致の拠点を選んだ提案は 409 で断られ、黙って本社 PC で動かない", async () => {
    const ctx = await setupHqAndSites();

    const { proposal } = await ctx.hqApp.launchProposals.createOrFind({
      kind: "owner-task",
      sourceKey: "hq-refuse-target-1",
      project: "Concordia",
      title: "使えない拠点への転送テスト",
      body: "黙って本社 PC で動かしてはならない",
    });

    // 未接続拠点 → 409 site_disconnected
    const offlineRes = await ctx.hqApp.app.request(`/v1/launch-proposals/${proposal.id}/run`, {
      method: "POST",
      headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({ stages: ["implement"], commander: "claude", target: "site:site-offline" }),
    });
    expect(offlineRes.status).toBe(409);
    expect(await offlineRes.json()).toMatchObject({
      error: "launch_proposal_site_target_unavailable",
      site_id: "site-offline",
      reason: "site_disconnected",
    });

    // 持ち主不一致拠点 → 409 owner_mismatch
    const mismatchRes = await ctx.hqApp.app.request(`/v1/launch-proposals/${proposal.id}/run`, {
      method: "POST",
      headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({ stages: ["implement"], commander: "claude", target: "site:site-other" }),
    });
    expect(mismatchRes.status).toBe(409);
    expect(await mismatchRes.json()).toMatchObject({
      error: "launch_proposal_site_target_unavailable",
      site_id: "site-other",
      reason: "owner_mismatch",
    });

    // 未登録拠点 → 409 unknown_site
    const unknownRes = await ctx.hqApp.app.request(`/v1/launch-proposals/${proposal.id}/run`, {
      method: "POST",
      headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({ stages: ["implement"], commander: "claude", target: "site:no-such-site" }),
    });
    expect(unknownRes.status).toBe(409);

    // 不正書式の実行先 → 400 invalid_launch_proposal_input
    const badFormatRes = await ctx.hqApp.app.request(`/v1/launch-proposals/${proposal.id}/run`, {
      method: "POST",
      headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({ stages: ["implement"], commander: "claude", target: "cloud-run" }),
    });
    expect(badFormatRes.status).toBe(400);

    // いずれも本社 PC で黙って起動せず、券もできず、提案は pending のまま
    expect(ctx.hqSpawns).toHaveLength(0);
    expect(ctx.siteASpawns).toHaveLength(0);
    expect(await ctx.hqApp.ownerTickets.list()).toHaveLength(0);
    expect((await ctx.hqApp.launchProposals.findById(proposal.id))?.state).toBe("pending");
  }, 30_000);

  it("拠点での見送り (dismiss) が本社へ返送され、無関係な拠点からのなりすまし status は拒否される", async () => {
    const ctx = await setupHqAndSites();

    const { proposal: hqProposal } = await ctx.hqApp.launchProposals.createOrFind({
      kind: "agent-request",
      sourceKey: "hq-dismiss-site-1",
      project: "Concordia",
      title: "拠点で見送る提案",
      body: "不要な変更",
      issuer: "dots",
    });

    const fwd = await ctx.hqApp.app.request(`/v1/launch-proposals/${hqProposal.id}/run`, {
      method: "POST",
      headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({ stages: ["design"], commander: "claude", target: "site:site-a" }),
    });
    expect(fwd.status).toBe(200);

    await vi.waitFor(async () => {
      expect(await ctx.siteAApp.launchProposals.list()).toHaveLength(1);
    });
    const [siteProposal] = await ctx.siteAApp.launchProposals.list();

    // 別人拠点 (site-other) からのなりすまし status 適用は拒否される
    const spoof = await ctx.hqApp.launchProposals.applySiteProposalStatus("site-other", {
      v: 1,
      type: "proposal-status",
      hq_proposal_id: hqProposal.id,
      site_proposal_id: siteProposal!.id,
      state: "launched",
      updated_at: Date.now(),
    });
    expect(spoof.applied).toBe(false);
    expect((await ctx.hqApp.launchProposals.findById(hqProposal.id))?.state).toBe("site_pending");

    // 拠点 A で見送る → 本社側が dismissed に更新される
    const dismissRes = await ctx.siteAApp.app.request(`/v1/launch-proposals/${siteProposal!.id}/dismiss`, {
      method: "POST",
      headers: { "content-type": "application/json", ...ctx.siteAAdminHeaders },
      body: JSON.stringify({ reason: "拠点側で不要と判断" }),
    });
    expect(dismissRes.status).toBe(200);

    await vi.waitFor(async () => {
      const hqUpdated = await ctx.hqApp.launchProposals.findById(hqProposal.id);
      expect(hqUpdated?.state).toBe("dismissed");
      expect(hqUpdated?.dismiss_reason).toBe("拠点側で不要と判断");
    });
    expect(await ctx.hqApp.ownerTickets.list()).toHaveLength(0);
    expect(await ctx.siteAApp.ownerTickets.list()).toHaveLength(0);
  }, 30_000);

  it("受け入れ条件 4 (J7 維持確認): 本社からの直接起動は other として断られ、本社からの返信も拠点の個人契約セッションへ渡されない", async () => {
    // 1. 連合経路の起動 (`launch_via: "federation"`) は他の証拠が揃っていても必ず other → 個人契約では拒否
    expect(isFederationLaunch({ launch_via: FEDERATION_LAUNCH_VIA })).toBe(true);
    const origin = resolveLaunchOrigin({
      federation: true,
      adminTokenVerified: true,
      actor: { platform: "discord", userId: HQ_OWNER_ID },
      authority: bindInputAuthority(parseOwnerPrincipal({ ownerDiscordIds: HQ_OWNER_ID })),
    });
    expect(origin).toBe("other");
    expect(personalContractLaunchRefusal(origin)).not.toBeNull();

    // 2. 本社から届いた返信 (ingress) は、持ち主の ID が載っていても個人契約セッションへ渡さない (J7)
    const injected: unknown[] = [];
    const egress: string[] = [];
    const registry = createRemoteThreadRegistry(new MemorySettingsStore(), "test.site.threads");
    const nowSec = Math.floor(Date.now() / 1000);
    await registry.record("222222222222222222", { guildId: "111111111111111111", siteId: null, at: nowSec * 1000 });
    const site = createRemoteSessionSite({
      registry,
      buildPrompt: (t, b) => `${t}\n${b}`,
      spawn: async () => ({ ok: true }),
      resolveWorkspace: async () => ({ ok: true, key: "Cc", cwd: "/tmp/cc" }),
      inputAuthority: bindInputAuthority(parseOwnerPrincipal({ ownerDiscordIds: HQ_OWNER_ID })),
      findSessionByChannel: () => "site-personal-session-1",
      channelOfSession: () => "222222222222222222",
      runsOnPersonalContract: () => true,
      inject: (payload) => injected.push(payload),
      requestEgress: async (req) => {
        egress.push(req.text);
        return { ok: true };
      },
      log: silentLog,
    });

    await site.handleEvent({
      type: "ingress",
      guild_id: "111111111111111111",
      channel_id: "222222222222222222",
      message_id: "333333333333333333",
      author_id: HQ_OWNER_ID,
      author_label: "owner",
      text: "本社からの返信",
      ts: nowSec,
      actor: { platform: "discord", user_id: HQ_OWNER_ID },
      expires_at: nowSec + 300,
    });
    expect(injected).toHaveLength(0);
    expect(egress).toEqual([SITE_HQ_INPUT_REFUSED]);

    // 3. 本社の券を載せた proposal-offer は wire protocol で拒否される
    const forgedOffer = parseFederationFrame(
      JSON.stringify({
        v: 1,
        type: "proposal-offer",
        hq_proposal_id: "lp_forged",
        kind: "owner-task",
        title: "偽装",
        body: "券付き",
        ticket_id: "ot_hq_forged",
        expires_at: Date.now() + 60_000,
      }),
    );
    expect(forgedOffer.ok).toBe(false);
  });
});
