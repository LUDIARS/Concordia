/**
 * 拠点タグの「候補に出る条件」と Villa 停止時の degrade を固定するテスト。
 *
 * 純関数側 (forum-site-routing.test.ts) では出せない性質 —
 * Villa への実 fetch と拠点レジストリの突き合わせ — をここで押さえる。
 */

import { beforeEach, describe, expect, it } from "vitest";
import { makeTestDbPort } from "../../tests/helpers/db.js";
import type { DbPort } from "../db/port/types.js";
import { MemorySettingsStore } from "../admin/settings-store.js";
import { makeFederationSitesRepo } from "../db/federation-sites-repo.js";
import { SecretBox } from "../shared/secret-box.js";
import { createFederationRuntime } from "./runtime.js";
import { VillaClient } from "../villa/client.js";
import type { FederationEnv } from "./env.js";

const secretBox = new SecretBox(Buffer.alloc(32, 9));

// 連合ロールは起動しない (このテストはタグ候補の解決だけを見る)。
const env: FederationEnv = {
  listenEnabled: false,
  listenHost: "127.0.0.1",
  listenPort: null,
  hqUrl: null,
  siteId: null,
  siteToken: null,
  outboxMaxRows: 100,
  outboxTtlSec: 3600,
  allowAnyRemote: false,
};

function villaClientReturning(pcs: unknown): VillaClient {
  return new VillaClient({
    fetchImpl: (async () => new Response(JSON.stringify({ state: { pcs } }), {
      status: 200,
      headers: { "content-type": "application/json" },
    })) as typeof fetch,
  });
}

describe("federation forum site tag candidates", () => {
  let db: DbPort;

  beforeEach(() => {
    db = makeTestDbPort().port;
  });

  it("villa_pc_id 未設定の拠点はタグ候補に出ない", async () => {
    const sites = makeFederationSitesRepo(db, secretBox);
    await sites.ready;
    await sites.create({ siteId: "site-a" });
    await sites.create({ siteId: "site-b" });
    await sites.setVillaPcId("site-a", "pc-haster");

    const runtime = createFederationRuntime({
      db,
      secretBox,
      version: "test",
      env,
      villaClient: villaClientReturning([
        { id: "pc-haster", name: "HASTER" },
        { id: "pc-yidhra", name: "YIDHRA" },
      ]),
    });
    await runtime.ready;
    // 対応づけの無い site-b の PC (YIDHRA) は候補に含めない。
    expect(await runtime.listForumSiteTagNames()).toEqual(["HASTER"]);
  });

  it("失効した拠点はタグ候補に出ない", async () => {
    const sites = makeFederationSitesRepo(db, secretBox);
    await sites.ready;
    await sites.create({ siteId: "site-a" });
    await sites.setVillaPcId("site-a", "pc-haster");
    await sites.revoke("site-a");

    const runtime = createFederationRuntime({
      db,
      secretBox,
      version: "test",
      env,
      villaClient: villaClientReturning([{ id: "pc-haster", name: "HASTER" }]),
    });
    await runtime.ready;
    expect(await runtime.listForumSiteTagNames()).toEqual([]);
  });

  it("Villa 停止時は有効な拠点名 (無ければ site_id) をタグ候補にし、例外を出さない", async () => {
    const sites = makeFederationSitesRepo(db, secretBox);
    await sites.ready;
    await sites.create({ siteId: "site-a" });
    await sites.setVillaPcId("site-a", "pc-haster");
    await sites.setDepartments("site-a", ["guild-a"]);

    const runtime = createFederationRuntime({
      db,
      secretBox,
      version: "test",
      env,
      villaClient: new VillaClient({
        fetchImpl: (async () => { throw new Error("ECONNREFUSED"); }) as typeof fetch,
      }),
    });
    await runtime.ready;

    // 例外を投げず拠点名タグへ degrade すること (Concordia 本体を巻き込まない、 federation-link.md
    // §本社からのセッション起動)。 名前の無い拠点は site_id がタグになる。
    await expect(runtime.listForumSiteTagNames()).resolves.toEqual(["site-a"]);
    // 拠点タグが解決できなくても ingress の判定自体は例外にならない。
    expect(() => runtime.routeIngress({
      guild_id: "guild-a",
      channel_id: "c",
      message_id: "m",
      author_id: "a",
      author_label: "a",
      text: "t",
      ts: 0,
      applied_tag_names: ["HASTER"],
    })).not.toThrow();
  });
});

describe("/spawn site: と担当プロジェクト (2026-10-07)", () => {
  let db: DbPort;
  beforeEach(() => { db = makeTestDbPort().port; });
  const settings = () => new MemorySettingsStore();

  it("担当プロジェクトから拠点を引き、listener が無ければ拠点へ渡さず理由を返す", async () => {
    const sites = makeFederationSitesRepo(db, secretBox);
    await sites.ready;
    await sites.create({ siteId: "melpot", name: "MELPOT" });
    const runtime = createFederationRuntime({ db, secretBox, version: "test", env, settings: settings(), villaClient: villaClientReturning([]) });
    await runtime.ready;
    await runtime.apiDeps.siteProjects?.set("melpot", ["Mp"]);
    expect(runtime.sitesForProject("Mp")).toEqual([{ siteId: "melpot", name: "MELPOT" }]);
    expect(runtime.sitesForProject("Fg")).toEqual([]);
    expect(runtime.listSpawnSites()).toEqual([{ siteId: "melpot", name: "MELPOT" }]);
    const input = { guildId: "111111111111111111", channelId: "222222222222222222", authorId: null, title: "t", body: "", options: {} };
    expect(runtime.routeSiteSpawn({ ...input, site: "nowhere" })).toEqual({ ok: false, reason: "unknown_site" });
    expect(runtime.routeSiteSpawn({ ...input, site: "melpot" })).toEqual({ ok: false, reason: "listener_unavailable" });
  });
});
