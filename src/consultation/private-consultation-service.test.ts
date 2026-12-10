import { describe, expect, it } from "vitest";
import { testDbPort, makeTestDb } from "../../tests/helpers/db.js";
import { DepartmentsRepo } from "../db/departments-repo.js";
import { PrivateConsultationsRepo } from "../db/private-consultations-repo.js";
import { DepartmentSettingsSchema } from "../departments/settings.js";
import { PrivateConsultationService } from "./private-consultation-service.js";

const intake = { topic: "評価面談の伝え方", skill_level: "初級", role_title: "マネージャー", purpose: "" };

async function setup(options: {
  launchers?: string[];
  privateSetting?: Record<string, unknown>;
  subsidiary?: string | null;
  projectless?: boolean;
} = {}) {
  const db = makeTestDb();
  const departments = new DepartmentsRepo(testDbPort(db));
  const store = new PrivateConsultationsRepo(testDbPort(db));
  const department = await departments.create({
    subsidiary_id: options.subsidiary ?? null,
    name: "技術相談課",
    slug: "tech-consulting",
    settings: DepartmentSettingsSchema.parse({ private: options.privateSetting ?? { enabled: true } }),
  });
  const roster: Record<string, "manager" | "executive"> = { "900": "manager", "901": "executive" };
  const launchers = new Set(options.launchers ?? ["900", "901"]);
  let clock = 100;
  const service = new PrivateConsultationService({
    store,
    department: (id) => departments.find(id),
    approvers: (minRole) => Object.entries(roster)
      .filter(([, role]) => minRole === "manager" || role === "executive")
      .map(([id]) => id),
    canLaunch: (userId) => launchers.has(userId),
    isProjectless: () => options.projectless ?? false,
    now: () => clock++,
  });
  return { service, store, department, departments };
}

describe("PrivateConsultationService.start", () => {
  it("opens a consultation for a requester who may launch and adds the approvers as viewers", async () => {
    const { service, department } = await setup({ launchers: ["900", "901", "111"] });
    const started = await service.start({ departmentId: department.id, runtimeSubsidiaryId: null, requesterUserId: "111", intake });
    if (!started.ok) throw new Error(started.error);
    expect(started.needsApproval).toBe(false);
    expect(started.consultation).toMatchObject({ status: "open", approved_by: "111", requester_user_id: "111" });
    expect(started.members.map((m) => [m.platform_user_id, m.reason])).toEqual([
      ["111", "requester"], ["900", "approver"], ["901", "approver"],
    ]);
    expect(service.intakeOf(started.consultation)).toEqual(intake);
  });

  it("waits for approval when the requester cannot launch, limited to executives when configured", async () => {
    const { service, department } = await setup({ privateSetting: { enabled: true, approver_min_role: "executive" } });
    const started = await service.start({ departmentId: department.id, runtimeSubsidiaryId: null, requesterUserId: "111", intake });
    if (!started.ok) throw new Error(started.error);
    expect(started.needsApproval).toBe(true);
    expect(started.consultation.status).toBe("pending_approval");
    expect(started.members.map((m) => m.platform_user_id)).toEqual(["111", "901"]);
  });

  it("rejects departments that do not accept private consultations, belong to another company, or need a project", async () => {
    const closed = await setup({ privateSetting: { enabled: false } });
    expect(await closed.service.start({ departmentId: closed.department.id, runtimeSubsidiaryId: null, requesterUserId: "111", intake }))
      .toEqual({ ok: false, error: "department_not_private" });

    const child = await setup({ subsidiary: "glab", projectless: true });
    expect(await child.service.start({ departmentId: child.department.id, runtimeSubsidiaryId: null, requesterUserId: "111", intake }))
      .toEqual({ ok: false, error: "department_other_organization" });
    const head = await setup();
    expect(await head.service.start({ departmentId: head.department.id, runtimeSubsidiaryId: "glab", requesterUserId: "111", intake }))
      .toEqual({ ok: false, error: "department_other_organization" });

    const projectBound = await setup({ subsidiary: "glab", projectless: false });
    expect(await projectBound.service.start({ departmentId: projectBound.department.id, runtimeSubsidiaryId: "glab", requesterUserId: "111", intake }))
      .toEqual({ ok: false, error: "subsidiary_requires_projectless" });

    const archived = await setup();
    await archived.departments.setArchived(archived.department.id, true);
    expect(await archived.service.start({ departmentId: archived.department.id, runtimeSubsidiaryId: null, requesterUserId: "111", intake }))
      .toEqual({ ok: false, error: "department_archived" });
  });

  it("opens a subsidiary consultation for a projectless department and records the company (tech-consultation.md §6)", async () => {
    const { service, department } = await setup({ subsidiary: "glab", projectless: true, launchers: ["900", "901", "111"] });
    const started = await service.start({ departmentId: department.id, runtimeSubsidiaryId: "glab", requesterUserId: "111", intake });
    if (!started.ok) throw new Error(started.error);
    expect(started.consultation).toMatchObject({ subsidiary_id: "glab", status: "open" });
  });

  it("narrows approvers to the viewer candidates but never adds people outside the roster", async () => {
    const { service, department } = await setup({ launchers: ["900", "901", "111"] });
    const started = await service.start({
      departmentId: department.id, runtimeSubsidiaryId: null, requesterUserId: "111", intake,
      viewerCandidates: ["901", "777"],
    });
    if (!started.ok) throw new Error(started.error);
    expect(started.members.map((m) => [m.platform_user_id, m.reason])).toEqual([["111", "requester"], ["901", "approver"]]);
  });

  it("requires the required intake items", async () => {
    const { service, department } = await setup();
    expect(await service.start({
      departmentId: department.id, runtimeSubsidiaryId: null, requesterUserId: "111", intake: { ...intake, role_title: " " },
    })).toEqual({ ok: false, error: "intake_incomplete" });
  });
});

describe("PrivateConsultationService approval and members", () => {
  async function pending() {
    const ctx = await setup();
    const started = await ctx.service.start({ departmentId: ctx.department.id, runtimeSubsidiaryId: null, requesterUserId: "111", intake });
    if (!started.ok) throw new Error(started.error);
    return { ...ctx, id: started.consultation.id };
  }

  it("lets a viewer with launch rights approve once", async () => {
    const { service, id } = await pending();
    expect(await service.approve(id, "111")).toEqual({ ok: false, error: "not_allowed" });
    expect(await service.approve(id, "555")).toEqual({ ok: false, error: "not_allowed" });
    const approved = await service.approve(id, "900");
    expect(approved.ok && approved.consultation.approved_by).toBe("900");
    expect(await service.approve(id, "901")).toEqual({ ok: false, error: "not_pending_approval" });
  });

  it("lets only the requester and approvers invite or remove, and never removes the requester (CC-CONSULT-INV-02)", async () => {
    const { service, store, id } = await pending();
    expect(await service.invite(id, "111", "333")).toMatchObject({ ok: true, member: { reason: "invited", added_by: "111" } });
    expect(await service.invite(id, "333", "444")).toEqual({ ok: false, error: "not_allowed" });
    expect(await service.remove(id, "900", "111")).toEqual({ ok: false, error: "cannot_remove_requester" });
    expect(await service.remove(id, "900", "333")).toEqual({ ok: true, removed: true });
    expect((await store.members(id)).map((m) => m.platform_user_id)).toEqual(["111", "900", "901"]);
  });

  it("reports the current membership of a user", async () => {
    const { service, id } = await pending();
    expect((await service.memberOf(id, "900"))?.reason).toBe("approver");
    expect(await service.memberOf(id, "555")).toBeNull();
  });

  it("closes idempotently and refuses member changes afterwards", async () => {
    const { service, id } = await pending();
    expect(await service.close(id)).toBe(true);
    expect(await service.close(id)).toBe(false);
    expect(await service.invite(id, "111", "333")).toEqual({ ok: false, error: "consultation_closed" });
  });
});

describe("PrivateConsultationService reopen / requester deletion (2026-10-06 neco 指示)", () => {
  async function closedConsultation() {
    const h = await setup({ launchers: ["900", "901", "111"] });
    const started = await h.service.start({ departmentId: h.department.id, runtimeSubsidiaryId: null, requesterUserId: "111", intake });
    if (!started.ok) throw new Error(started.error);
    await h.store.setChannel(started.consultation.id, "chan-1");
    return { ...h, id: started.consultation.id };
  }

  it("lets only the requester reopen a closed consultation, restarting its clock and wrap", async () => {
    const { service, store, id } = await closedConsultation();
    expect(await service.reopen(id, "111")).toEqual({ ok: false, error: "consultation_open" });
    await service.close(id);
    expect(await service.reopen(id, "900")).toEqual({ ok: false, error: "requester_only" });
    const reopened = await service.reopen(id, "111");
    if (!reopened.ok) throw new Error(reopened.error);
    expect(reopened.consultation).toMatchObject({ status: "open", closed_at: null, wrap_status: "pending" });
    expect((await store.find(id))?.approved_at).toBeGreaterThan(0);
  });

  it("does not reopen into an archived department", async () => {
    const { service, departments, department, id } = await closedConsultation();
    await service.close(id);
    await departments.setArchived(department.id, true);
    expect(await service.reopen(id, "111")).toEqual({ ok: false, error: "department_archived" });
  });

  it("lets the requester delete the channel after the session ends, and not twice", async () => {
    const { service, store, id } = await closedConsultation();
    expect(await service.markChannelDeletedByOwner(id, "111")).toEqual({ ok: false, error: "consultation_open" });
    await service.close(id);
    expect(await service.markChannelDeletedByOwner(id, "222")).toEqual({ ok: false, error: "requester_or_approver_only" });
    expect(await service.markChannelDeletedByOwner(id, "111")).toEqual({ ok: true, channelId: "chan-1" });
    expect((await store.find(id))?.channel_deleted_at).not.toBeNull();
    expect(await service.markChannelDeletedByOwner(id, "111")).toEqual({ ok: false, error: "channel_deleted" });
    expect(await service.reopen(id, "111")).toEqual({ ok: false, error: "channel_deleted" });
  });
});

describe("PrivateConsultationService deletion by an approver (2026-10-06 neco 指示「管理者は押せるようにしといて」)", () => {
  it("lets an approver delete but not resume, and rejects an invited viewer", async () => {
    const h = await setup({ launchers: ["900", "901", "111"] });
    const started = await h.service.start({ departmentId: h.department.id, runtimeSubsidiaryId: null, requesterUserId: "111", intake });
    if (!started.ok) throw new Error(started.error);
    const id = started.consultation.id;
    await h.store.setChannel(id, "chan-1");
    await h.store.addMember({ consultation_id: id, platform_user_id: "333", reason: "invited", added_by: "111" });
    await h.service.close(id);
    expect(await h.service.reopen(id, "900")).toEqual({ ok: false, error: "requester_only" });
    expect(await h.service.markChannelDeletedByOwner(id, "333")).toEqual({ ok: false, error: "requester_or_approver_only" });
    expect(await h.service.markChannelDeletedByOwner(id, "900")).toEqual({ ok: true, channelId: "chan-1" });
  });
});
