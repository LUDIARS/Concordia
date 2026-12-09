import { beforeEach, describe, expect, it } from "vitest";
import { makeTestDb } from "../../tests/helpers/db.js";
import { RequesterHmacKeyring, requesterDigestsForAllVersions } from "../org-budget/requester-hmac.js";
import { ConsultRequesterBlocksRepo } from "./consult-requester-blocks-repo.js";
import { PersonalDataRepo } from "./personal-data-repo.js";

// ID と鍵はすべて架空の値。
const ALICE = "100000000000000001";
const BOB = "100000000000000002";
const KEY1 = { version: 1, key: Buffer.alloc(32, 1) };
const KEY2 = { version: 2, key: Buffer.alloc(32, 2) };

let db: ReturnType<typeof makeTestDb>;
let keyring: RequesterHmacKeyring;
let repo: PersonalDataRepo;

function session(id: string, metadata: Record<string, unknown>): void {
  db.prepare(`INSERT INTO sessions (id, provider, repo_path, host, started_at, status, last_seen_at, metadata) VALUES (?, 'consult-api', '/r', 'h', 10, 'ended', 10, ?)`)
    .run(id, JSON.stringify(metadata));
}

beforeEach(() => {
  db = makeTestDb();
  keyring = new RequesterHmacKeyring([KEY1, KEY2]);
  repo = new PersonalDataRepo(db, {
    requesterHmacs: (platform, userId) => requesterDigestsForAllVersions(keyring, platform, userId).map((digest) => digest.hmac),
  });
  session("s-alice", { discord_requester_user_id: ALICE, consult_api: { vendor: "anthropic", requester: { platform: "discord", id: ALICE } }, subsidiary_id: "sub" });
  session("s-inherit", { personal_budget_requester: { subsidiaryId: "sub", discordUserId: ALICE } });
  session("s-bob", { discord_requester_user_id: BOB });
  db.prepare(`INSERT INTO consult_intake_vouchers (id, platform, requester_id, created_at, expires_at) VALUES ('v1', 'discord', ?, 1, 2), ('v2', 'discord', ?, 1, 2)`).run(ALICE, BOB);
  // 予算の依頼者は版 1 の HMAC でひも付いている (書き出しと削除は全部の版で引く)。
  const v1 = keyring.digest(1, "discord", ALICE).hmac;
  db.prepare(`INSERT INTO org_budget_people (id, company_id, display_name, created_at, created_day, last_used_at) VALUES ('p1', 'hq', 'Alice', 1, 'd', 1)`).run();
  db.prepare(`INSERT INTO org_budget_person_links (id, person_id, platform, hmac, key_version, created_at, updated_at) VALUES ('l1', 'p1', 'discord', ?, 1, 1, 1)`).run(v1);
  new ConsultRequesterBlocksRepo(db, keyring).add({ platform: "discord", requesterId: ALICE, reason: "詳細", reasonKind: "policy_violation", nowMs: 1_000 });
});

describe("PersonalDataRepo: 相談の依頼者の ID と組織キー予算の表", () => {
  it("書き出す: セッションの依頼者の項目・受付の控え・止めた印・予算の行 (HMAC の行は本人の ID から全部の版で引く)", () => {
    const out = repo.exportPerson("discord", ALICE);
    expect(out.incomplete).toEqual([]);
    expect(out.stores.sessions).toEqual([
      { session_id: "s-alice", started_at: 10, keys: ["discord_requester_user_id", "consult_api.requester"] },
      { session_id: "s-inherit", started_at: 10, keys: ["personal_budget_requester"] },
    ]);
    expect(out.stores.consult_intake_vouchers).toHaveLength(1);
    expect(out.stores.consult_requester_blocks).toEqual([{ reason_kind: "policy_violation", created_at: 1_000, erased_at: null }]);
    expect(out.stores.org_budget_people).toEqual([expect.objectContaining({ display_name: "Alice" })]);
    expect(out.stores.org_budget_person_links).toHaveLength(1);
  });

  it("消す: ID を落とし、 控えと予算の行を消し、 規約違反の印だけを残したと返す", () => {
    const report = repo.erasePersonWithReport("discord", ALICE, 5_000);
    expect(report.incomplete).toEqual([]);
    expect(report.retained).toEqual([{ reason_kind: "policy_violation", created_at: 1_000 }]);
    expect(report.counts).toMatchObject({ sessions: 2, consult_intake_vouchers: 1, consult_requester_blocks: 1, org_budget_person_links: 1, org_budget_people: 1 });
    const meta = (id: string) => JSON.parse((db.prepare(`SELECT metadata FROM sessions WHERE id = ?`).get(id) as { metadata: string }).metadata);
    expect(meta("s-alice")).toEqual({ consult_api: { vendor: "anthropic" }, subsidiary_id: "sub" });
    expect(meta("s-inherit")).toEqual({});
    expect(meta("s-bob")).toEqual({ discord_requester_user_id: BOB });
    expect(db.prepare(`SELECT requester_id FROM consult_intake_vouchers`).all()).toEqual([{ requester_id: BOB }]);
    expect(db.prepare(`SELECT reason, erased_at FROM consult_requester_block_marks`).all()).toEqual([{ reason: "", erased_at: 5_000 }]);
    // 消した記録には ID を残さない。
    expect(JSON.stringify(db.prepare(`SELECT * FROM privacy_erasure_log`).all())).not.toContain(ALICE);
    // 残した印のほかは、 書き出しても何も出ない。
    const after = repo.exportPerson("discord", ALICE);
    const leftover = Object.entries(after.stores).filter(([, rows]) => rows.length > 0).map(([store]) => store);
    expect(leftover).toEqual(["consult_requester_blocks"]);
  });

  it("HMAC の鍵が無ければ、 予算の表と HMAC の印は届かなかったと返す", () => {
    const keyless = new PersonalDataRepo(db);
    expect(keyless.exportPerson("discord", ALICE).incomplete).toContain("org_budget_people");
    const report = keyless.erasePersonWithReport("discord", ALICE, 5_000);
    expect(report.incomplete).toContain("org_budget_person_links");
    expect(report.counts.sessions).toBe(2);
    expect(db.prepare(`SELECT COUNT(*) AS n FROM org_budget_people`).get()).toEqual({ n: 1 });
  });
});
