import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { PrivateConsultationsRepo } from "./private-consultations-repo.js";

const base = {
  subsidiary_id: null,
  department_id: "dept_qa",
  requester_user_id: "111",
  status: "pending_approval" as const,
  intake_json: JSON.stringify({ topic: "t", skill_level: "初級", role_title: "学生", purpose: "" }),
};

describe("PrivateConsultationsRepo", () => {
  it("tracks a consultation through channel, approval, session and closing", async () => {
    const repo = new PrivateConsultationsRepo(testDbPort(makeTestDb()));
    const created = await repo.create(base, 1);
    expect(created).toMatchObject({ status: "pending_approval", channel_id: null, session_id: null });
    await repo.setChannel(created.id, "chan-1", 2);
    expect((await repo.findByChannel("chan-1"))?.id).toBe(created.id);

    expect(await repo.markOpen(created.id, "222", 3)).toBe(true);
    expect(await repo.markOpen(created.id, "333", 4)).toBe(false);
    expect(await repo.find(created.id)).toMatchObject({ status: "open", approved_by: "222", approved_at: 3 });

    await repo.setSession(created.id, "sess-1", 5);
    expect((await repo.findBySession("sess-1"))?.id).toBe(created.id);

    expect(await repo.markClosed(created.id, 6)).toBe(true);
    expect(await repo.markClosed(created.id, 7)).toBe(false);
    expect(await repo.find(created.id)).toMatchObject({ status: "closed", closed_at: 6 });
  });

  it("walks the closure states once each and lists what the sweep needs (tech-consultation.md §7)", async () => {
    const repo = new PrivateConsultationsRepo(testDbPort(makeTestDb()));
    const id = (await repo.create(base, 1)).id;
    await repo.setChannel(id, "chan-1", 2);
    await repo.markOpen(id, "222", 3);
    expect((await repo.listOpen()).map((row) => row.id)).toEqual([id]);
    expect((await repo.find(id))?.wrap_status).toBe("pending");

    await repo.markClosed(id, 10);
    expect(await repo.listOpen()).toEqual([]);
    expect((await repo.listClosedPendingWrap()).map((row) => row.id)).toEqual([id]);

    expect(await repo.advanceWrap(id, "pending", "asking", 11)).toBe(true);
    expect(await repo.advanceWrap(id, "pending", "asking", 12)).toBe(false);
    expect(await repo.find(id)).toMatchObject({ wrap_status: "asking", share_asked_at: 11 });
    expect((await repo.listAsking()).map((row) => row.id)).toEqual([id]);

    expect(await repo.advanceWrap(id, "asking", "done", 20)).toBe(true);
    expect((await repo.listDoneWithChannel()).map((row) => row.id)).toEqual([id]);
    await repo.markChannelDeleted(id, 21);
    expect(await repo.listDoneWithChannel()).toEqual([]);
    expect((await repo.find(id))?.channel_deleted_at).toBe(21);
  });

  it("keeps members with their reason and restores a removed member as re-added", async () => {
    const repo = new PrivateConsultationsRepo(testDbPort(makeTestDb()));
    const { id } = await repo.create(base, 1);
    await repo.addMember({ consultation_id: id, platform_user_id: "111", reason: "requester", added_by: "111" }, 1);
    await repo.addMember({ consultation_id: id, platform_user_id: "222", reason: "approver", added_by: "system" }, 1);
    await repo.addMember({ consultation_id: id, platform_user_id: "333", reason: "invited", added_by: "111" }, 2);
    // 既存の閲覧者を加え直しても理由は変えない。
    await repo.addMember({ consultation_id: id, platform_user_id: "222", reason: "invited", added_by: "111" }, 3);
    expect((await repo.members(id)).map((m) => [m.platform_user_id, m.reason])).toEqual([
      ["111", "requester"], ["222", "approver"], ["333", "invited"],
    ]);

    expect(await repo.removeMember(id, "333", 4)).toBe(true);
    expect(await repo.removeMember(id, "333", 5)).toBe(false);
    expect((await repo.members(id)).map((m) => m.platform_user_id)).toEqual(["111", "222"]);

    await repo.addMember({ consultation_id: id, platform_user_id: "333", reason: "invited", added_by: "222" }, 6);
    expect((await repo.members(id)).find((m) => m.platform_user_id === "333")).toMatchObject({ added_by: "222", added_at: 6 });
  });
});
