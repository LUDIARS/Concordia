import { beforeEach, describe, expect, it } from "vitest";
import { makeTestDb } from "../../tests/helpers/db.js";
import { CONSULT_INTAKE_VOUCHER_TTL_SEC, ConsultIntakeVouchersRepo, ConsultRequesterBlocksRepo } from "./consult-intake-repo.js";
import { CostOneShotCallsRepo } from "./cost-one-shot-calls-repo.js";
import { SessionsRepo } from "./sessions-repo.js";
import { RequesterHmacKeyring } from "../org-budget/requester-hmac.js";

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

describe("ConsultRequesterBlocksRepo (consult-intake-repo からの再輸出)", () => {
  it("止める・一覧・やめる (依頼者は HMAC で持ち、 一覧に ID を出さない)", () => {
    const repo = new ConsultRequesterBlocksRepo(db, new RequesterHmacKeyring([{ version: 1, key: Buffer.alloc(32, 7) }]));
    repo.add({ platform: "discord", requesterId: "11111", reason: "abuse", nowSec: 1 });
    repo.add({ platform: "discord", requesterId: "11111", reason: "again", nowSec: 2 });
    expect(repo.has("discord", "11111")).toBe(true);
    expect(repo.has("slack", "11111")).toBe(false);
    expect(repo.list()).toEqual([expect.objectContaining({ platform: "discord", reason: "again", reason_kind: "other", created_at: 1000 })]);
    expect(JSON.stringify(repo.list())).not.toContain("11111");
    expect(repo.remove("discord", "11111")).toBe(true);
    expect(repo.has("discord", "11111")).toBe(false);
  });
});

describe("CostOneShotCallsRepo.consultApiUsageSince", () => {
  it("相談 API の行だけを、 依頼者・セッションで絞って数える (計上できない行も数える)", () => {
    const repo = new CostOneShotCallsRepo(db);
    const row = (ts: number, meta: Record<string, unknown>, cost = 0.5) => repo.insert({
      ts, service: "concordia", provider: "anthropic-api", prompt: "", status: "ok", cost_usd: cost, metadata_json: JSON.stringify(meta),
    });
    row(100, { kind: "consult-api", session_id: "s1", requester: "r1", priced: true });
    row(200, { kind: "consult-api", session_id: "s2", requester: "r1", priced: false }, 0);
    row(300, { kind: "consult-api", session_id: "s3", requester: "r2", priced: true });
    row(300, { kind: "other", session_id: "s1", requester: "r1" });
    expect(repo.consultApiUsageSince({ sinceMs: 0, requester: "r1" })).toEqual({ turns: 2, usd: 0.5, unpriced: 1 });
    expect(repo.consultApiUsageSince({ sinceMs: 150, requester: "r1" })).toEqual({ turns: 1, usd: 0, unpriced: 1 });
    expect(repo.consultApiUsageSince({ sinceMs: 0, sessionId: "s1" })).toEqual({ turns: 1, usd: 0.5, unpriced: 0 });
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
