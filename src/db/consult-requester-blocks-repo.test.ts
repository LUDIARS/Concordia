import { beforeEach, describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { RequesterHmacKeyring } from "../org-budget/requester-hmac.js";
import { eraseConsultBlocksForPerson } from "./consult-requester-blocks-person.js";
import { ConsultRequesterBlocksRepo, ConsultRequesterBlocksUnavailableError } from "./consult-requester-blocks-repo.js";

// ID と鍵はすべて架空の値。
const ALICE = "100000000000000001";
const BOB = "100000000000000002";
const KEY1 = { version: 1, key: Buffer.alloc(32, 1) };
const KEY2 = { version: 2, key: Buffer.alloc(32, 2) };

let db: ReturnType<typeof makeTestDb>;

beforeEach(() => {
  db = makeTestDb();
});

const marks = () => db.prepare(`SELECT platform, key_version, reason_kind, reason, created_at, erased_at FROM consult_requester_block_marks ORDER BY id`).all();
const rawIdStored = () => JSON.stringify(db.prepare(`SELECT * FROM consult_requester_block_marks`).all()).includes(ALICE);

describe("ConsultRequesterBlocksRepo", () => {
  it("生の ID を持たず、 HMAC と鍵の版と理由の種類で持つ", async () => {
    const repo = new ConsultRequesterBlocksRepo(testDbPort(db), new RequesterHmacKeyring([KEY1]));
    await repo.add({ platform: "discord", requesterId: ALICE, reason: "規約に反する依頼", reasonKind: "policy_violation", nowMs: 5_000 });
    expect(rawIdStored()).toBe(false);
    expect(marks()).toEqual([{ platform: "discord", key_version: 1, reason_kind: "policy_violation", reason: "規約に反する依頼", created_at: 5_000, erased_at: null }]);
    expect(await repo.has("discord", ALICE)).toBe(true);
    expect(await repo.has("discord", BOB)).toBe(false);
  });

  it("鍵が無ければ止める操作は例外、 印が 1 つでもあれば止める (fail-closed)", async () => {
    const keyless = new ConsultRequesterBlocksRepo(testDbPort(db), null);
    await expect(keyless.add({ platform: "discord", requesterId: ALICE, reason: "", nowMs: 1 })).rejects.toThrow(ConsultRequesterBlocksUnavailableError);
    expect(await keyless.has("discord", BOB)).toBe(false);
    await new ConsultRequesterBlocksRepo(testDbPort(db), new RequesterHmacKeyring([KEY1])).add({ platform: "discord", requesterId: ALICE, reason: "", nowMs: 1 });
    expect(await keyless.has("discord", BOB)).toBe(true);
    expect(await keyless.has("slack", "U12345")).toBe(false);
  });

  it("古い版で当たったら書き込みの版へ書き直す。 照合できない版の印が残れば止める", async () => {
    await new ConsultRequesterBlocksRepo(testDbPort(db), new RequesterHmacKeyring([KEY1])).add({ platform: "discord", requesterId: ALICE, reason: "", nowMs: 1 });
    const both = new ConsultRequesterBlocksRepo(testDbPort(db), new RequesterHmacKeyring([KEY1, KEY2]));
    expect(await both.has("discord", ALICE)).toBe(true);
    expect(marks()).toEqual([expect.objectContaining({ key_version: 2 })]);
    // 版 1 の鍵しか無い起動では、 版 2 の印を照合できないので、 その platform の依頼者は止める。
    const onlyOld = new ConsultRequesterBlocksRepo(testDbPort(db), new RequesterHmacKeyring([KEY1]));
    expect(await onlyOld.has("discord", BOB)).toBe(true);
    // 持ち主が印を確かめて行 ID で消せば止まらなくなる。
    const id = (db.prepare(`SELECT id FROM consult_requester_block_marks`).get() as { id: number }).id;
    expect(await onlyOld.removeMark(id)).toBe(true);
    expect(await onlyOld.has("discord", BOB)).toBe(false);
  });

  it("旧い表 (生の ID) は鍵が無くても引け、 鍵がある起動で HMAC の印へ移して消す", async () => {
    db.prepare(`INSERT INTO consult_requester_blocks (platform, requester_id, reason, created_at) VALUES ('discord', ?, 'old', 7)`).run(ALICE);
    db.prepare(`INSERT INTO consult_requester_blocks (platform, requester_id, reason, created_at) VALUES ('discord', 'not-an-id', '', 8)`).run();
    expect(await new ConsultRequesterBlocksRepo(testDbPort(db), null).has("discord", ALICE)).toBe(true);
    const repo = new ConsultRequesterBlocksRepo(testDbPort(db), new RequesterHmacKeyring([KEY1]));
    expect(await repo.migrateLegacy()).toBe(1);
    expect(db.prepare(`SELECT COUNT(*) AS n FROM consult_requester_blocks`).get()).toEqual({ n: 0 });
    expect(marks()).toEqual([expect.objectContaining({ reason_kind: "other", reason: "old", created_at: 7_000 })]);
    expect(await repo.has("discord", ALICE)).toBe(true);
    expect(rawIdStored()).toBe(false);
  });

  it("人ごとの削除: 規約違反の印は理由の文を消して残し、 ほかの印は消す (D12)", async () => {
    const keyring = new RequesterHmacKeyring([KEY1]);
    const repo = new ConsultRequesterBlocksRepo(testDbPort(db), keyring);
    await repo.add({ platform: "discord", requesterId: ALICE, reason: "規約違反の詳細", reasonKind: "policy_violation", nowMs: 100 });
    await repo.add({ platform: "discord", requesterId: BOB, reason: "その他", reasonKind: "other", nowMs: 200 });
    const hmacOf = (id: string) => [keyring.digest(1, "discord", id).hmac];

    const alice = await eraseConsultBlocksForPerson(testDbPort(db), "discord", ALICE, hmacOf(ALICE), 999);
    expect(alice.retained).toEqual([{ reason_kind: "policy_violation", created_at: 100 }]);
    expect(marks()).toContainEqual(expect.objectContaining({ reason_kind: "policy_violation", reason: "", created_at: 100, erased_at: 999 }));
    expect(await repo.has("discord", ALICE)).toBe(true);
    // 2 回目も同じ結果 (削除の時刻は最初のまま)。
    await eraseConsultBlocksForPerson(testDbPort(db), "discord", ALICE, hmacOf(ALICE), 2_000);
    expect(marks()).toContainEqual(expect.objectContaining({ erased_at: 999 }));

    const bob = await eraseConsultBlocksForPerson(testDbPort(db), "discord", BOB, hmacOf(BOB), 999);
    expect(bob).toEqual({ changed: 1, retained: [] });
    expect(await repo.has("discord", BOB)).toBe(false);
  });

  it("規約違反の印だけを、 止めた日から期限で消す", async () => {
    const repo = new ConsultRequesterBlocksRepo(testDbPort(db), new RequesterHmacKeyring([KEY1]));
    await repo.add({ platform: "discord", requesterId: ALICE, reason: "", reasonKind: "policy_violation", nowMs: 100 });
    await repo.add({ platform: "discord", requesterId: BOB, reason: "", reasonKind: "other", nowMs: 100 });
    expect(await repo.purgePolicyViolationsOlderThan(101, 10)).toBe(1);
    expect(await repo.has("discord", ALICE)).toBe(false);
    expect(await repo.has("discord", BOB)).toBe(true);
  });
});
