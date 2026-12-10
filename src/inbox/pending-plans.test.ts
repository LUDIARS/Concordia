/** @implements spec/feature/approval-inbox.md — CC-INBOX-PLAN-01 */
import { afterEach, describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { DirectorRepo } from "../director/repo.js";
import { DirectorService } from "../director/service.js";
import { SessionsRepo } from "../db/sessions-repo.js";
import { pendingPlans } from "./pending-plans.js";
import { inboxItems } from "./read-model.js";
import { buildDigestText } from "./digest.js";
import { buildSessionReturnNotice, shouldNotifyOnReturn } from "./session-return-notice.js";

const dbs: ReturnType<typeof makeTestDb>[] = [];
afterEach(() => { for (const db of dbs.splice(0)) db.close(); });
async function fixture() {
  const db = makeTestDb(); dbs.push(db);
  const sessions = new SessionsRepo(testDbPort(db));
  for (const id of ["s1", "s2"]) await sessions.insertSession({
    id, provider: "codex-cli", repo_path: "repo", repo_origin: null, branch: "main", host: "h",
    started_at: 1, last_seen_at: 1, transcript_path: null, metadata: null,
  });
  const repo = new DirectorRepo(testDbPort(db));
  let now = 1000;
  const service = new DirectorService({ repo, genius: { query: async () => [] }, scoreMin: 0.8, now: () => now++ });
  const create = async (sessionId: string) => {
    const c = await service.createCase({ title: "Check @everyone", goal: "design", project: "Cc", session_id: sessionId,
      steps: [{ kind: "plan", title: "Plan" }] });
    return { case_id: c.case.id, step_id: c.steps[0].id };
  };
  const submit = (ids: Awaited<ReturnType<typeof create>>) => service.submitPlan({ ...ids, markdown: "# plan\n## 受け入れ条件\n- works" });
  return { db, repo, service, create, submit };
}

describe("Design plan unanswered notices", () => {
  it("includes plan-only return notices and digest without also counting a blocked step", async () => {
    const f = await fixture(); const ids = await f.create("s1"); await f.submit(ids);
    const plans = await pendingPlans(testDbPort(f.db), "s1");
    expect(plans).toHaveLength(1);
    expect(shouldNotifyOnReturn({ sessionActive: true, unansweredCount: plans.length, lastNotifiedAt: null, nowMs: 2000 })).toBe(true);
    const notice = buildSessionReturnNotice({ questions: [], plans, guildId: null, channelId: null });
    expect(notice).toContain("Design plan v1");
    expect(notice).toContain("1 件");
    expect(notice).not.toContain("@everyone");
    const items = await inboxItems(testDbPort(f.db));
    expect(items).toHaveLength(1);
    expect(items[0].kind).toBe("design-plan-approval");
    expect(buildDigestText(items, 2000)).toContain("Design plan 承認待ち 1");
  });

  it("uses the latest version and removes approve, revise and discard answers", async () => {
    for (const action of ["approve", "revise", "discard"] as const) {
      const f = await fixture(); const ids = await f.create("s1"); await f.submit(ids); await f.submit(ids);
      expect((await pendingPlans(testDbPort(f.db))).map(x => x.version)).toEqual([2]);
      await expect(f.service.decidePlan({ ...ids, action, version: 1, instruction: "change" })).rejects.toThrow("superseded");
      await f.service.decidePlan({ ...ids, action, version: 2, instruction: "change" });
      expect(await pendingPlans(testDbPort(f.db))).toEqual([]);
      expect(await inboxItems(testDbPort(f.db))).toEqual([]);
      expect((await f.repo.listDecisions(ids.case_id)).find(x => x.plan_version === 2)?.human_answered_at).not.toBeNull();
      if (action === "revise") {
        await expect(f.service.decidePlan({ ...ids, action: "approve", version: 2 })).rejects.toThrow("already answered");
        await f.submit(ids);
        expect((await pendingPlans(testDbPort(f.db))).map(x => x.version)).toEqual([3]);
      }
    }
  });

  it("scopes session returns and excludes ended sessions", async () => {
    const f = await fixture(); await f.submit(await f.create("s1")); await f.submit(await f.create("s2"));
    expect((await pendingPlans(testDbPort(f.db), "s1")).map(x => x.sessionId)).toEqual(["s1"]);
    f.db.prepare("UPDATE sessions SET status = 'ended' WHERE id = 's1'").run();
    expect(await pendingPlans(testDbPort(f.db), "s1")).toEqual([]);
    expect((await pendingPlans(testDbPort(f.db))).map(x => x.sessionId)).toEqual(["s2"]);
  });

  it("counts mixed notices within the same item limit and orders by actual timestamp", async () => {
    const f = await fixture(); await f.submit(await f.create("s1"));
    const text = buildSessionReturnNotice({ plans: await pendingPlans(testDbPort(f.db), "s1"), guildId: null, channelId: null, maxListed: 1,
      questions: [{ id: 1, question: "later question", discordMessageId: null, ts: 5 }] });
    expect(text).toContain("2 件");
    expect(text).toContain("Design plan v1");
    expect(text).toContain("ほか 1 件");
    expect(text).not.toContain("later question");
  });
});
