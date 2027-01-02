/**
 * 連合の情報保全 (運営エンジン項目 2) の実ソケット統合テスト。
 *
 * - 拠点 inbox: 処理失敗でも ack 済みイベントが拠点に残り、再接続で再処理される。
 * - 拠点 outbox: 本社停止中に出した egress が台帳に残り、接続後に配送される。
 * - 本社受領台帳: 同じ request_id の再送で Discord 投稿を二重実行しない。
 */

import { join } from "node:path";
import { describe, expect, it, vi } from "vitest";
import { SecretBox } from "../src/shared/secret-box.js";
import { makeFederationSitesRepo } from "../src/db/federation-sites-repo.js";
import { makeFederationOutboxRepo } from "../src/db/federation-outbox-repo.js";
import { makeFederationPreservationRepo } from "../src/db/federation-preservation-repo.js";
import { createFederationConnections } from "../src/federation/hq-connections.js";
import { startFederationListener } from "../src/federation/hq-listener.js";
import { startFederationSiteClient } from "../src/federation/site-client.js";
import { makeTestDb, makeTestDir, testDbPort } from "./helpers/db.js";
import { registerCleanup } from "./helpers/cleanup.js";

const secretBox = new SecretBox(Buffer.alloc(32, 3));

function testConfigCachePath(): string {
  return join(makeTestDir("concordia-federation-preservation-"), ".federation-config-cache.json");
}

async function startHq(port = 0, handlers: {
  egress?: () => Promise<{ ok: boolean; error?: string }>;
  mirror?: () => Promise<{ ok: boolean; guildId?: string; channelId?: string; error?: string }>;
} = {}, existingDb?: ReturnType<typeof testDbPort>) {
  const db = existingDb ?? testDbPort(makeTestDb());
  const sites = makeFederationSitesRepo(db, secretBox);
  await sites.ready;
  const outbox = makeFederationOutboxRepo(db, { maxRows: 100, ttlSec: 3600 });
  const listener = await startFederationListener({
    host: "127.0.0.1",
    port,
    sites,
    outbox,
    receipts: makeFederationPreservationRepo(db),
    connections: createFederationConnections(),
    hqVersion: "test-hq",
    handleEgressRequest: handlers.egress ? async () => handlers.egress!() : undefined,
    handleMirrorOpen: handlers.mirror ? async () => handlers.mirror!() : undefined,
  });
  registerCleanup(() => listener.close());
  return { listener, sites, outbox, db, url: `ws://127.0.0.1:${listener.port}/federation/ws` };
}

function sitePreservation() {
  return makeFederationPreservationRepo(testDbPort(makeTestDb()));
}

describe("federation preservation", () => {
  it("site inbox: 処理失敗した event が残り、再接続で再処理される (ack 済みでも失われない)", async () => {
    const hq = await startHq();
    const { token } = await hq.sites.create({ siteId: "site-a" });
    const preservation = sitePreservation();
    let attempts = 0;
    const makeClient = () => {
      const client = startFederationSiteClient({
        hqUrl: hq.url,
        siteId: "site-a",
        token,
        siteVersion: "test-site",
        configCachePath: testConfigCachePath(),
        preservation,
        onEvent: () => {
          attempts += 1;
          if (attempts === 1) throw new Error("handler boom");
        },
      });
      registerCleanup(() => client.stop());
      return client;
    };

    const first = makeClient();
    await vi.waitFor(() => expect(first.isLinked()).toBe(true));
    await hq.listener.enqueue("site-a", { n: 1 });
    // 1 回目は失敗するが、inbox に残ったうえで ack される (本社 outbox は掃ける)。
    await vi.waitFor(() => expect(attempts).toBe(1));
    await vi.waitFor(async () => expect(await hq.outbox.pendingCount("site-a")).toBe(0));
    expect(await preservation.listUnprocessedInbox(10)).toHaveLength(1);
    first.stop();

    // 再起動 (新しいクライアント) で未処理分が再処理される。
    const second = makeClient();
    await vi.waitFor(() => expect(attempts).toBe(2));
    await vi.waitFor(async () => expect(await preservation.listUnprocessedInbox(10)).toEqual([]));
    second.stop();
  });

  it("site outbox: 本社停止中に出した egress が接続後に配送され、台帳から消える", async () => {
    // 先に本社を立てて拠点を登録し、ポートを控えて止める。
    const probe = await startHq();
    const { token } = await probe.sites.create({ siteId: "site-a" });
    const port = probe.listener.port;
    const url = probe.url;
    probe.listener.close();

    const preservation = sitePreservation();
    const client = startFederationSiteClient({
      hqUrl: url,
      siteId: "site-a",
      token,
      siteVersion: "test-site",
      configCachePath: testConfigCachePath(),
      preservation,
    });
    registerCleanup(() => client.stop());

    // 本社が居ない間に出した発言は失敗で捨てられず outbox に残る。
    const resultPromise = client.requestEgress({ guildId: "g1", channelId: "c1", text: "hello" });
    await vi.waitFor(async () => expect(await preservation.listOutbox(10)).toHaveLength(1));

    // 本社が戻ると再接続時の再送で配送され、待ち合わせも解決する。
    let egressCount = 0;
    const hq = await startHq(port, { egress: async () => { egressCount += 1; return { ok: true }; } }, probe.db);
    expect(hq.listener.port).toBe(port);
    await expect(resultPromise).resolves.toMatchObject({ ok: true });
    expect(egressCount).toBe(1);
    await vi.waitFor(async () => expect(await preservation.listOutbox(10)).toEqual([]));
    client.stop();
  });

  it("hq receipts: 同じ request_id の再送で egress / mirror を二重実行しない", async () => {
    let egressCount = 0;
    let mirrorCount = 0;
    const hq = await startHq(0, {
      egress: async () => { egressCount += 1; return { ok: true }; },
      mirror: async () => { mirrorCount += 1; return { ok: true, guildId: "g1", channelId: "mirror-1" }; },
    });
    const { token } = await hq.sites.create({ siteId: "site-a" });
    const preservation = sitePreservation();
    const client = startFederationSiteClient({
      hqUrl: hq.url,
      siteId: "site-a",
      token,
      siteVersion: "test-site",
      configCachePath: testConfigCachePath(),
      preservation,
    });
    registerCleanup(() => client.stop());
    await vi.waitFor(() => expect(client.isLinked()).toBe(true));

    const input = { requestId: "req-fixed", guildId: "g1", channelId: "c1", text: "hello" };
    expect((await client.requestEgress(input)).ok).toBe(true);
    // 結果が返れば拠点 outbox から消える。
    await vi.waitFor(async () => expect(await preservation.listOutbox(10)).toEqual([]));
    // 同じ id の再送 (結果喪失後の再依頼) は保存した結果が返り、再実行されない。
    expect((await client.requestEgress(input)).ok).toBe(true);
    expect(egressCount).toBe(1);
    // 同じ id で中身が違う依頼は実行されない。
    const conflict = await client.requestEgress({ ...input, text: "other" });
    expect(conflict.ok).toBe(false);
    expect(egressCount).toBe(1);

    const mirror1 = await client.requestMirrorOpen({ sessionId: "sess-1", title: "t", text: "x" });
    const mirror2 = await client.requestMirrorOpen({ sessionId: "sess-1", title: "t2", text: "y" });
    expect(mirror1).toMatchObject({ ok: true, channel_id: "mirror-1" });
    expect(mirror2).toMatchObject({ ok: true, channel_id: "mirror-1" });
    expect(mirrorCount).toBe(1);
    client.stop();
  });
});
