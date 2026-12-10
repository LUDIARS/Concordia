import { beforeEach, describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { CONSULT_INTAKE_VOUCHER_TTL_SEC, ConsultIntakeVouchersRepo, ConsultRequesterBlocksRepo } from "./consult-intake-repo.js";
import { SessionsRepo } from "./sessions-repo.js";
import { RequesterHmacKeyring } from "../org-budget/requester-hmac.js";

let db: ReturnType<typeof makeTestDb>;

beforeEach(() => {
  db = makeTestDb();
});

describe("ConsultIntakeVouchersRepo", () => {
  const issue = (repo: ConsultIntakeVouchersRepo, nowSec = 1000) =>
    repo.issue({ platform: "discord", requesterId: "111", subsidiaryId: "sub", guildId: "g", channelId: "c", nowSec });

  it("控えは 1 回だけ、 期限内だけ使える", async () => {
    const repo = new ConsultIntakeVouchersRepo(testDbPort(db));
    const id = await issue(repo);
    expect(await repo.redeem(id, 1001)).toMatchObject({ platform: "discord", requester_id: "111", subsidiary_id: "sub", redeemed_at: 1001 });
    expect(await repo.redeem(id, 1002)).toBeNull();
    const late = await issue(repo);
    expect(await repo.redeem(late, 1000 + CONSULT_INTAKE_VOUCHER_TTL_SEC)).toBeNull();
    expect(await repo.redeem("unknown", 1000)).toBeNull();
  });

  it("同時に使っても控えを使えるのは 1 回だけ", async () => {
    const repo = new ConsultIntakeVouchersRepo(testDbPort(db));
    const id = await issue(repo);
    const results = await Promise.all([repo.redeem(id, 1001), repo.redeem(id, 1001), repo.redeem(id, 1001)]);
    expect(results.filter((row) => row !== null)).toHaveLength(1);
  });

  it("古い控えを消す", async () => {
    const repo = new ConsultIntakeVouchersRepo(testDbPort(db));
    await issue(repo, 1000);
    await issue(repo, 1000 + 3 * 86_400);
    expect(db.prepare("SELECT COUNT(*) AS n FROM consult_intake_vouchers").get()).toEqual({ n: 1 });
  });
});

describe("ConsultRequesterBlocksRepo (consult-intake-repo からの再輸出)", () => {
  it("止める・一覧・やめる (依頼者は HMAC で持ち、 一覧に ID を出さない)", async () => {
    const repo = new ConsultRequesterBlocksRepo(testDbPort(db), new RequesterHmacKeyring([{ version: 1, key: Buffer.alloc(32, 7) }]));
    await repo.add({ platform: "discord", requesterId: "11111", reason: "abuse", nowSec: 1 });
    await repo.add({ platform: "discord", requesterId: "11111", reason: "again", nowSec: 2 });
    expect(await repo.has("discord", "11111")).toBe(true);
    expect(await repo.has("slack", "11111")).toBe(false);
    expect(await repo.list()).toEqual([expect.objectContaining({ platform: "discord", reason: "again", reason_kind: "other", created_at: 1000 })]);
    expect(JSON.stringify(await repo.list())).not.toContain("11111");
    expect(await repo.remove("discord", "11111")).toBe(true);
    expect(await repo.has("discord", "11111")).toBe(false);
  });
});

describe("SessionsRepo.clearConsultApiStartupTask", () => {
  it("保存期間を過ぎた相談 API のセッションの初回指示の全文だけを消す", async () => {
    const repo = new SessionsRepo(testDbPort(db));
    const insert = (id: string, provider: string, startedAt: number) => repo.insertSession({
      id, provider, repo_path: "/cw", repo_origin: null, branch: null, host: "h", started_at: startedAt, last_seen_at: startedAt,
      transcript_path: null, metadata: JSON.stringify({ discord_startup_task: "全文", model: "m" }), department_id: null,
    } as never);
    await insert("old", "consult-api", 100);
    await insert("new", "consult-api", 10_000);
    await insert("cli", "claude-code", 100);
    expect(await repo.clearConsultApiStartupTask(1000)).toBe(1);
    expect(JSON.parse((await repo.findSession("old"))!.metadata!)).toEqual({ model: "m" });
    expect(JSON.parse((await repo.findSession("new"))!.metadata!)).toHaveProperty("discord_startup_task");
    expect(JSON.parse((await repo.findSession("cli"))!.metadata!)).toHaveProperty("discord_startup_task");
  });
});
