import { beforeEach, describe, expect, it } from "vitest";
import { makeTestDb } from "../../tests/helpers/db.js";
import { CONSULT_INTAKE_VOUCHER_TTL_SEC, ConsultIntakeVouchersRepo, ConsultRequesterBlocksRepo } from "./consult-intake-repo.js";
import { SessionsRepo } from "./sessions-repo.js";

let db: ReturnType<typeof makeTestDb>;

beforeEach(() => {
  db = makeTestDb();
});

describe("ConsultIntakeVouchersRepo", () => {
  const issue = (repo: ConsultIntakeVouchersRepo, nowSec = 1000) =>
    repo.issue({ platform: "discord", requesterId: "111", subsidiaryId: "sub", guildId: "g", channelId: "c", nowSec });

  it("控えは 1 回だけ、 期限内だけ使える", () => {
    const repo = new ConsultIntakeVouchersRepo(db);
    const id = issue(repo);
    expect(repo.redeem(id, 1001)).toMatchObject({ platform: "discord", requester_id: "111", subsidiary_id: "sub", redeemed_at: 1001 });
    expect(repo.redeem(id, 1002)).toBeNull();
    const late = issue(repo);
    expect(repo.redeem(late, 1000 + CONSULT_INTAKE_VOUCHER_TTL_SEC)).toBeNull();
    expect(repo.redeem("unknown", 1000)).toBeNull();
  });

  it("古い控えを消す", () => {
    const repo = new ConsultIntakeVouchersRepo(db);
    issue(repo, 1000);
    issue(repo, 1000 + 3 * 86_400);
    expect(db.prepare("SELECT COUNT(*) AS n FROM consult_intake_vouchers").get()).toEqual({ n: 1 });
  });
});

describe("ConsultRequesterBlocksRepo", () => {
  it("止める・一覧・やめる", () => {
    const repo = new ConsultRequesterBlocksRepo(db);
    repo.add({ platform: "discord", requesterId: "111", reason: "abuse", nowSec: 1 });
    repo.add({ platform: "discord", requesterId: "111", reason: "again", nowSec: 2 });
    expect(repo.has("discord", "111")).toBe(true);
    expect(repo.has("slack", "111")).toBe(false);
    expect(repo.list()).toEqual([{ platform: "discord", requester_id: "111", reason: "again", created_at: 1 }]);
    expect(repo.remove("discord", "111")).toBe(true);
    expect(repo.has("discord", "111")).toBe(false);
  });
});

describe("SessionsRepo.clearConsultApiStartupTask", () => {
  it("保存期間を過ぎた相談 API のセッションの初回指示の全文だけを消す", () => {
    const repo = new SessionsRepo(db);
    const insert = (id: string, provider: string, startedAt: number) => repo.insertSession({
      id, provider, repo_path: "/cw", repo_origin: null, branch: null, host: "h", started_at: startedAt, last_seen_at: startedAt,
      transcript_path: null, metadata: JSON.stringify({ discord_startup_task: "全文", model: "m" }), department_id: null,
    } as never);
    insert("old", "consult-api", 100);
    insert("new", "consult-api", 10_000);
    insert("cli", "claude-code", 100);
    expect(repo.clearConsultApiStartupTask(1000)).toBe(1);
    expect(JSON.parse(repo.findSession("old")!.metadata!)).toEqual({ model: "m" });
    expect(JSON.parse(repo.findSession("new")!.metadata!)).toHaveProperty("discord_startup_task");
    expect(JSON.parse(repo.findSession("cli")!.metadata!)).toHaveProperty("discord_startup_task");
  });
});
