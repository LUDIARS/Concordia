import type Database from "better-sqlite3";
import { afterEach, beforeEach, describe, expect, it } from "vitest";
import { makeTestDbPort } from "../../tests/helpers/db.js";
import type { DbPort } from "./port/types.js";
import { makeFederationSitesRepo } from "./federation-sites-repo.js";
import { SecretBox } from "../shared/secret-box.js";

const secretBox = new SecretBox(Buffer.alloc(32, 7));

describe("FederationSitesRepo", () => {
  let db: Database.Database;
  let port: DbPort;

  beforeEach(() => {
    ({ db, port } = makeTestDbPort());
  });

  afterEach(() => db.close());

  it("issues a token once, stores it encrypted, and verifies in constant-time compare", async () => {
    const repo = makeFederationSitesRepo(port, secretBox, () => 100);
    await repo.ready;
    const { row, token } = await repo.create({ siteId: "site-a", name: "拠点A" });
    expect(row.site_id).toBe("site-a");
    expect(row.status).toBe("active");
    // 平文トークンが DB に載っていないこと (at-rest 暗号化)。
    expect(row.token_enc).not.toContain(token);
    expect(row.token_enc.startsWith("enc:v1:")).toBe(true);

    expect(await repo.verifyToken("site-a", token)).toBe(true);
    expect(await repo.verifyToken("site-a", token + "x")).toBe(false);
    expect(await repo.verifyToken("unknown", token)).toBe(false);
  });

  it("revoke stops verification and records the timestamp", async () => {
    const repo = makeFederationSitesRepo(port, secretBox, () => 200);
    await repo.ready;
    const { token } = await repo.create({ siteId: "site-b" });
    expect(await repo.revoke("site-b")).toBe(true);
    expect(await repo.verifyToken("site-b", token)).toBe(false);
    expect(repo.find("site-b")?.status).toBe("revoked");
    expect(repo.find("site-b")?.revoked_at).toBe(200);
    // 二重 revoke は no-op。
    expect(await repo.revoke("site-b")).toBe(false);
  });

  it("touchConnected / touchSeen update liveness columns", async () => {
    let now = 300;
    const repo = makeFederationSitesRepo(port, secretBox, () => now);
    await repo.ready;
    await repo.create({ siteId: "site-c" });
    await repo.touchConnected("site-c", "1.2.3", "darwin");
    expect(repo.find("site-c")?.last_connected_at).toBe(300);
    expect(repo.find("site-c")?.site_version).toBe("1.2.3");
    expect(repo.find("site-c")?.platform).toBe("darwin");
    await repo.touchConnected("site-c", "1.2.4");
    expect(repo.find("site-c")?.platform).toBeNull();
    now = 350;
    await repo.touchSeen("site-c");
    // 死活の時刻は写しへ当てないので、 DB を読み直す一覧で確かめる。
    expect((await repo.listCurrent()).find((site) => site.site_id === "site-c")?.last_seen_at).toBe(350);
  });
});
