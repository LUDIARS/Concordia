import { Hono } from "hono";
import { describe, expect, it } from "vitest";

import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { PersonalDataRepo } from "../db/personal-data-repo.js";
import { DEFAULT_RETENTION_POLICY } from "../retention/policy.js";
import { notCoveredStores } from "../retention/not-covered.js";
import { ADMIN_TOKEN_HEADER } from "../admin/admin-actor.js";
import { adminActorGuard } from "./admin-actor-guard.js";
import { privacyRouter } from "./privacy.js";
import { ConsultRequesterBlocksRepo } from "../db/consult-requester-blocks-repo.js";
import { RequesterHmacKeyring, requesterDigestsForAllVersions } from "../org-budget/requester-hmac.js";

const ALICE = "100000000000000001";
// 架空の管理トークン。
const TOKEN = "test-admin-token";

const KEYRING = new RequesterHmacKeyring([{ version: 1, key: Buffer.alloc(32, 3) }]);

function makeApp(configuredToken: string | null = TOKEN) {
  const db = makeTestDb();
  db.prepare(`INSERT INTO chat_messages (channel, author_label, ts, text, metadata) VALUES ('ops', 'Alice', 1, 'Alice の発言', ?)`)
    .run(JSON.stringify({ discord_user_id: ALICE, discord_message_id: "1" }));
  db.prepare(`INSERT INTO staff_members (platform, platform_user_id, first_seen_at, last_seen_at, updated_at) VALUES ('discord', ?, 1, 1, 1)`)
    .run(ALICE);
  const app = new Hono().route("/v1/privacy", privacyRouter({
    repo: new PersonalDataRepo(testDbPort(db), {
      requesterHmacs: (platform, userId) => requesterDigestsForAllVersions(KEYRING, platform, userId).map((digest) => digest.hmac),
    }),
    authorize: adminActorGuard(configuredToken),
    notCovered: () => notCoveredStores(DEFAULT_RETENTION_POLICY, 7),
    policyViolationBlockDays: () => 365,
  }));
  // 既定では管理トークンを付けて呼ぶ。 付けない・違う値は第 3 引数で渡す。
  const request = (path: string, init: RequestInit = {}, token: string | null = TOKEN) => {
    const headers = new Headers(init.headers);
    if (token !== null) headers.set(ADMIN_TOKEN_HEADER, token);
    return app.request(path, { ...init, headers });
  };
  return { db, app: { request } };
}

const erase = (confirm: unknown): RequestInit => ({
  method: "DELETE", headers: { "content-type": "application/json" }, body: JSON.stringify({ confirm }),
});

describe("privacyRouter", () => {
  it("exports one person's data", async () => {
    const { app } = makeApp();
    const res = await app.request(`/v1/privacy/people/discord/${ALICE}`);
    expect(res.status).toBe(200);
    const body = await res.json() as { stores: { chat_messages: Array<{ text: string }>; staff_members: unknown[] } };
    expect(body.stores.chat_messages.map((row) => row.text)).toEqual(["Alice の発言"]);
    expect(body.stores.staff_members).toHaveLength(1);
  });

  it("erases only when the body repeats the user id", async () => {
    const { app, db } = makeApp();
    expect((await app.request(`/v1/privacy/people/discord/${ALICE}`, erase("someone-else"))).status).toBe(400);
    expect((db.prepare(`SELECT text FROM chat_messages`).get() as { text: string }).text).toBe("Alice の発言");

    const res = await app.request(`/v1/privacy/people/discord/${ALICE}`, erase(ALICE));
    expect(res.status).toBe(200);
    const erased = await res.json() as { ok: boolean; counts: Record<string, number>; not_covered: Array<{ store: string; max_days: number | null }> };
    expect(erased).toMatchObject({ ok: true, counts: { chat_messages: 1, staff_members: 1 } });
    // 削除が届かない保管庫と、 消えるまでの最長日数を返す。
    expect(erased.not_covered).toContainEqual(expect.objectContaining({ store: "log-archive/*.zip", max_days: 30 }));
    expect(erased.not_covered.some((entry) => entry.max_days === null)).toBe(true);
    expect((db.prepare(`SELECT text FROM chat_messages`).get() as { text: string }).text).toBe("");
  });

  it("規約違反で止めた印は残し、 残したもの・理由の種類・消える日を返す (D12)", async () => {
    const { app, db } = makeApp();
    await new ConsultRequesterBlocksRepo(testDbPort(db), KEYRING).add({
      platform: "discord", requesterId: ALICE, reason: "詳細", reasonKind: "policy_violation", nowMs: Date.UTC(2026, 11, 1),
    });
    const res = await app.request(`/v1/privacy/people/discord/${ALICE}`, erase(ALICE));
    const body = await res.json() as { retained: unknown[]; incomplete: string[]; not_covered: Array<{ store: string }> };
    expect(body.retained).toEqual([{
      store: "consult_requester_blocks", kept: expect.any(String), reason_kind: "policy_violation", expires_at: "2027-12-01T00:00:00.000Z",
    }]);
    expect(body.incomplete).toEqual([]);
    expect(body.not_covered.map((entry) => entry.store)).toEqual(expect.arrayContaining([
      expect.stringContaining("仮名の ID"), expect.stringContaining("組織キー予算の台帳"), expect.stringContaining("バックアップ"), expect.stringContaining("空き領域"),
    ]));
    // Revisor の状態 DB は人ごとの削除が無く、 期限 (最長 1 年) で消える。 Postgres のバックアップは世代の日数だけ延びる。
    const notCovered = body.not_covered as Array<{ store: string; max_days: number | null }>;
    expect(notCovered).toContainEqual(expect.objectContaining({ store: expect.stringContaining("Revisor の状態 DB"), max_days: 365 }));
    expect(notCovered).toContainEqual(expect.objectContaining({ store: expect.stringContaining("Postgres のバックアップ"), max_days: 3 }));
    expect(JSON.stringify(body)).not.toContain(ALICE);
  });

  it("rejects unknown platforms and ids with wildcard characters", async () => {
    const { app } = makeApp();
    expect((await app.request(`/v1/privacy/people/line/${ALICE}`)).status).toBe(400);
    expect((await app.request(`/v1/privacy/people/discord/1%25`)).status).toBe(400);
    // GitHub の login はハイフンを含められるが、 Discord の ID には使えない。
    expect((await app.request(`/v1/privacy/people/discord/a-b`)).status).toBe(400);
    expect((await app.request(`/v1/privacy/people/github/a-b`)).status).toBe(200);
  });

  describe("管理トークンの確認", () => {
    const chatText = (db: ReturnType<typeof makeTestDb>) => (db.prepare(`SELECT text FROM chat_messages`).get() as { text: string }).text;

    it("トークン無しは 401 で、 何も読めず消せない", async () => {
      const { app, db } = makeApp();
      const read = await app.request(`/v1/privacy/people/discord/${ALICE}`, {}, null);
      expect(read.status).toBe(401);
      expect(JSON.stringify(await read.json())).not.toContain("Alice の発言");
      expect((await app.request(`/v1/privacy/people/discord/${ALICE}`, erase(ALICE), null)).status).toBe(401);
      expect(chatText(db)).toBe("Alice の発言");
    });

    it("トークン不一致は 403 で、 何も読めず消せない", async () => {
      const { app, db } = makeApp();
      const read = await app.request(`/v1/privacy/people/discord/${ALICE}`, {}, "wrong-token");
      expect(read.status).toBe(403);
      expect(await read.json()).toMatchObject({ error: "admin_token_mismatch" });
      expect((await app.request(`/v1/privacy/people/discord/${ALICE}`, erase(ALICE), "wrong-token")).status).toBe(403);
      expect(chatText(db)).toBe("Alice の発言");
    });

    it("Cc 側でトークンが未設定なら、 トークンを付けても 403 で何も読めず消せない", async () => {
      const { app, db } = makeApp(null);
      const read = await app.request(`/v1/privacy/people/discord/${ALICE}`);
      expect(read.status).toBe(403);
      expect(await read.json()).toMatchObject({ error: "admin_token_not_configured" });
      expect((await app.request(`/v1/privacy/people/discord/${ALICE}`, erase(ALICE))).status).toBe(403);
      expect(chatText(db)).toBe("Alice の発言");
      expect((db.prepare(`SELECT COUNT(*) AS n FROM staff_members`).get() as { n: number }).n).toBe(1);
    });
  });
});
