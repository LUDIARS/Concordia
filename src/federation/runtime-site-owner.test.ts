/**
 * SPEC-FED-OWNER-CHECK (本社側): 拠点への起動・返信・回答は、 拠点が hello で名乗った持ち主の操作だけを渡す。
 * SPEC-FED-SITE-ACTIVITY (本社側): 配送したタスクの記録は、 本社がその拠点へ配送したスレッドの分だけ残す。
 */
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort, testSettingsStore } from "../../tests/helpers/db.js";
import { SecretBox } from "../shared/secret-box.js";
import { VillaClient } from "../villa/client.js";
import type { FederationRuntime } from "./runtime.js";
import type { FederationListenerDeps } from "./hq-listener.js";
import { parseFederationFrame, type FederationActivityReportFrame } from "./protocol.js";

vi.mock("./hq-listener.js", () => ({
  startFederationListener: vi.fn(async () => ({
    port: 12345, enqueue: vi.fn(async () => ({ seq: 1, dropped: 0 })), disconnect: vi.fn(), sendConfigUpdate: vi.fn(async () => true), send: vi.fn(), close: vi.fn(),
  })),
}));

const GUILD = "111111111111111111";
const THREAD = "222222222222222222";
const OWNER = "333333333333333333";
const OTHER = "444444444444444444";

describe("HQ-side site owner check", () => {
  let runtime: FederationRuntime | undefined;
  let db: ReturnType<typeof makeTestDb> | undefined;
  let createFederationRuntime: typeof import("./runtime.js")["createFederationRuntime"];
  let startFederationListener: typeof import("./hq-listener.js")["startFederationListener"];

  beforeEach(async () => {
    vi.resetModules();
    ({ startFederationListener } = await import("./hq-listener.js"));
    ({ createFederationRuntime } = await import("./runtime.js"));
  });

  afterEach(() => {
    runtime?.stop();
    db?.close();
    runtime = undefined;
    db = undefined;
    vi.clearAllMocks();
  });

  async function start(): Promise<{ deps: FederationListenerDeps; enqueue: ReturnType<typeof vi.fn> }> {
    db = makeTestDb();
    runtime = createFederationRuntime({
      db: testDbPort(db), secretBox: new SecretBox(Buffer.alloc(32, 9)), version: "test", settings: await testSettingsStore(db),
      env: {
        listenEnabled: true, listenHost: "127.0.0.1", listenPort: 12345,
        hqUrl: null, siteId: null, siteToken: null, outboxMaxRows: 100, outboxTtlSec: 3600, allowAnyRemote: false,
      },
      villaClient: new VillaClient({ fetchImpl: async () => new Response(JSON.stringify({ state: { pcs: [] } })) }),
    });
    await runtime.ready;
    await runtime.apiDeps.sites.create({ siteId: "site-a", name: "Site A" });
    await runtime.apiDeps.sites.setDepartments("site-a", [GUILD]);
    await runtime.startRoles();
    const mock = vi.mocked(startFederationListener);
    const deps = mock.mock.calls.at(-1)![0];
    const handle = await mock.mock.results.at(-1)!.value as { enqueue: ReturnType<typeof vi.fn> };
    return { deps, enqueue: handle.enqueue };
  }

  const spawnInput = (authorId: string | null) => ({
    site: "site-a", guildId: GUILD, channelId: THREAD, authorId, title: "t", body: "b", options: { project: "Concordia" },
  });
  const ingress = (authorId: string, extra: Record<string, unknown> = {}) => ({
    guild_id: GUILD, channel_id: THREAD, message_id: "555555555555555555", author_id: authorId, author_label: "x", text: "hi", ts: 1, ...extra,
  });

  it("does not route anything to a site that has not declared owners (old site / before hello)", async () => {
    const { enqueue } = await start();
    expect(runtime!.routeSiteSpawn(spawnInput(OWNER))).toEqual({ ok: false, reason: "site_owner_unknown" });
    // 配送していないスレッドは拠点の部署の中でも拠点へ渡さない (中 6: スレッドの記録だけで決める)。
    expect(runtime!.routeIngress(ingress(OWNER))).toEqual({ kind: "dropped" });
    expect(runtime!.checkSiteSpawn({ site: "site-a", authorId: OWNER })).toEqual({ ok: false, reason: "site_owner_unknown" });
    expect(enqueue).not.toHaveBeenCalled();
  });

  it("checks /spawn site: before anything is posted, and answers site ownership per delivered thread (案 A)", async () => {
    const { deps, enqueue } = await start();
    deps.recordSiteOwners!("site-a", [{ platform: "discord", user_id: OWNER }]);
    expect(runtime!.checkSiteSpawn({ site: "site-a", authorId: OTHER })).toEqual({ ok: false, reason: "not_site_owner" });
    expect(runtime!.checkSiteSpawn({ site: "site-a", authorId: OWNER })).toMatchObject({ ok: true, siteId: "site-a" });
    expect(enqueue).not.toHaveBeenCalled();
    expect(runtime!.isSiteOwnerForThread({ channelId: THREAD, userId: OWNER })).toBe(false);
    runtime!.routeSiteSpawn(spawnInput(OWNER));
    // スレッドの記録は DB に書いてから積む。
    await vi.waitFor(() => expect(enqueue).toHaveBeenCalledOnce());
    expect(runtime!.isSiteOwnerForThread({ channelId: THREAD, userId: OWNER })).toBe(true);
    expect(runtime!.isSiteOwnerForThread({ channelId: THREAD, userId: OTHER })).toBe(false);
  });

  it("puts expires_at on spawn and ingress so the site can refuse stale commands (高 3)", async () => {
    const { deps, enqueue } = await start();
    deps.recordSiteOwners!("site-a", [{ platform: "discord", user_id: OWNER }]);
    runtime!.routeSiteSpawn(spawnInput(OWNER));
    await vi.waitFor(() => expect(enqueue).toHaveBeenCalledOnce());
    const spawn = enqueue.mock.calls.at(-1)![1] as { ts: number; expires_at: number };
    expect(spawn.expires_at - spawn.ts).toBe(600);
    expect(runtime!.routeIngress(ingress(OWNER))).toEqual({ kind: "routed" });
    const sent = enqueue.mock.calls.at(-1)![1] as { expires_at?: number };
    expect(typeof sent.expires_at).toBe("number");
  });

  it("forgets the declared owners when the site is revoked (中 11)", async () => {
    const { deps } = await start();
    deps.recordSiteOwners!("site-a", [{ platform: "discord", user_id: OWNER }]);
    runtime!.apiDeps.disconnectSite!("site-a", "revoked");
    expect(runtime!.checkSiteSpawn({ site: "site-a", authorId: OWNER })).toEqual({ ok: false, reason: "site_owner_unknown" });
  });

  it("routes spawn, reply and answer only for the declared owner, carrying the actor", async () => {
    const { deps, enqueue } = await start();
    deps.recordSiteOwners!("site-a", [{ platform: "discord", user_id: OWNER }]);

    expect(runtime!.routeSiteSpawn(spawnInput(OTHER))).toEqual({ ok: false, reason: "not_site_owner" });
    expect(runtime!.routeSiteSpawn(spawnInput(null))).toEqual({ ok: false, reason: "actor_missing" });
    expect(enqueue).not.toHaveBeenCalled();

    expect(runtime!.routeSiteSpawn(spawnInput(OWNER))).toMatchObject({ ok: true, siteId: "site-a" });
    await vi.waitFor(() => expect(enqueue).toHaveBeenCalledOnce());
    const spawn = enqueue.mock.calls.at(-1)![1] as Record<string, unknown>;
    expect(spawn).toMatchObject({ type: "spawn", actor: { platform: "discord", user_id: OWNER }, options: { project: "Concordia" } });

    expect(runtime!.routeIngress(ingress(OTHER))).toEqual({ kind: "denied", reason: "not_site_owner", siteName: "Site A" });
    expect(runtime!.routeIngress(ingress(OTHER, { answer: { question_id: 1, option_indexes: [0] } }))).toMatchObject({ kind: "denied" });
    expect(runtime!.routeIngress(ingress(OWNER))).toEqual({ kind: "routed" });
    expect(enqueue.mock.calls.at(-1)![1]).toMatchObject({ type: "ingress", author_id: OWNER, actor: { platform: "discord", user_id: OWNER } });
  });

  it("denies a forum spawn by a non-owner instead of falling back to HQ", async () => {
    const { deps, enqueue } = await start();
    deps.recordSiteOwners!("site-a", [{ platform: "discord", user_id: OWNER }]);
    const forum = { guildId: GUILD, channelId: THREAD, title: "Site A で直して", body: "b", runtimeRules: [], appliedTagNames: ["Site A"] };
    expect(runtime!.routeForumSpawn({ ...forum, authorId: OTHER })).toEqual({ siteId: "site-a", siteName: "Site A", denied: "not_site_owner" });
    expect(enqueue).not.toHaveBeenCalled();
    // 下見 (タグ変更での再開) は記録も配送もしない (高 2)。
    expect(runtime!.routeForumSpawn({ ...forum, authorId: OWNER, preview: true })).toEqual({ siteId: "site-a", siteName: "Site A" });
    expect(enqueue).not.toHaveBeenCalled();
    expect(runtime!.routeForumSpawn({ ...forum, authorId: OWNER })).toEqual({ siteId: "site-a", siteName: "Site A" });
    await vi.waitFor(() => expect(enqueue).toHaveBeenCalledOnce());
  });

  it("forgets owners declared before when the site says hello again without them", async () => {
    const { deps } = await start();
    deps.recordSiteOwners!("site-a", [{ platform: "discord", user_id: OWNER }]);
    deps.recordSiteOwners!("site-a", null);
    expect(runtime!.routeSiteSpawn(spawnInput(OWNER))).toEqual({ ok: false, reason: "site_owner_unknown" });
  });

  it("keeps only deliveries HQ actually made to that site (C5)", async () => {
    const { deps, enqueue } = await start();
    deps.recordSiteOwners!("site-a", [{ platform: "discord", user_id: OWNER }]);
    runtime!.routeSiteSpawn(spawnInput(OWNER));
    await vi.waitFor(() => expect(enqueue).toHaveBeenCalledOnce());
    const parsed = parseFederationFrame({
      v: 1, type: "activity-report", date_iso: "2026-10-14", generated_at: 1, delivery_count: 2,
      deliveries: [
        { delivery_id: THREAD, status: "ended", started_at: 1, ended_at: 2 },
        { delivery_id: "999999999999999999", status: "ended", started_at: 1, ended_at: 2 },
      ],
    });
    if (!parsed.ok || parsed.frame.type !== "activity-report") throw new Error("fixture must parse");
    deps.handleActivityReport!("site-a", parsed.frame as FederationActivityReportFrame);
    await vi.waitFor(() => expect(runtime!.siteActivityFor("2026-10-14")).toHaveLength(1));
    const [entry] = runtime!.siteActivityFor("2026-10-14");
    expect(entry?.report.deliveries.map((d) => d.delivery_id)).toEqual([THREAD]);
    expect(entry?.report.delivery_count).toBe(1);
  });
});
