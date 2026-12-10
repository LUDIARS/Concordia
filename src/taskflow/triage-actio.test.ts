import { expect, it, vi } from "vitest";
import { ActioWorkflowClient, type ActioWorkflowTask } from "./actio-task-client.js";
import type { ActioTransport } from "./actio-transport.js";
import type { ActioBinding } from "./actio-binding.js";
import { triageTask } from "./triage-actio.js";

const binding: ActioBinding = {
  repoPath: "E:/Cc", project: "Concordia", projectId: "Cc", ownerId: "actio-local",
  authMode: "loopback", subsidiaryId: null, teamId: null,
};
const task: ActioWorkflowTask = {
  id: "candidate", title: "候補", description: "保存する本文", projectId: "Cc", ownerId: "actio-local", teamId: null,
  status: "open", source: "concordia.taskflow.v3", sourceRef: "run", pluginId: "concordia.taskflow.v3",
  pluginPayload: null, createdAt: "2026-11-01T00:00:00Z",
};

it.each([true, false])("reads back once after an unconfirmed response (applied=%s)", async (applied) => {
  let current = task;
  const request = vi.fn(async (_binding: ActioBinding, method: string, _path: string, body?: unknown) => {
    if (method === "GET") return { task: current };
    if (applied) current = { ...current, ...(body as Pick<ActioWorkflowTask, "description" | "status">) };
    throw new Error("response timed out");
  });
  const client = new ActioWorkflowClient({ request } as unknown as ActioTransport);
  expect(await client.cancelTriagedTask(binding, { task: triageTask(task), reason: "人間が承認" }, "marker"))
    .toBe(applied ? "cancelled" : "unknown");
  expect(request.mock.calls.map(([, method]) => method)).toEqual(["GET", "PATCH", "GET"]);
  expect(request.mock.calls[1]?.[3]).toEqual({ status: "cancelled", description: "保存する本文\n\nmarker\n人間が承認" });
});

it("does not patch a task whose current body differs from the approved snapshot", async () => {
  const request = vi.fn(async () => ({ task: { ...task, description: "更新済み" } }));
  const client = new ActioWorkflowClient({ request } as unknown as ActioTransport);
  expect(await client.cancelTriagedTask(binding, { task: triageTask(task), reason: "整理" }, "marker")).toBe("changed");
  expect(request).toHaveBeenCalledTimes(1);
});

const review = { ...task, title: "[確認] Concordia #42" };

it.each([
  { choice: { action: "confirmed", note: "" } as const, applied: true, outcome: "done", expectedStatus: "done" },
  { choice: { action: "confirmed", note: "" } as const, applied: false, outcome: "unknown", expectedStatus: "done" },
  { choice: { action: "problem", note: "表示が崩れる" } as const, applied: true, outcome: "problem", expectedStatus: "open" },
])("writes once and independently reads back $outcome", async ({ choice, applied, outcome, expectedStatus }) => {
  let current = review;
  const request = vi.fn(async (_binding: ActioBinding, method: string, _path: string, body?: unknown) => {
    if (method === "GET") return { task: current };
    if (applied) current = { ...current, ...(body as Pick<ActioWorkflowTask, "description" | "status">) };
    throw new Error("response timed out");
  });
  const client = new ActioWorkflowClient({ request } as unknown as ActioTransport);
  const decision = { ...choice, id: "approval-1", actor: "local-admin", at: 0 };
  await expect(client.recordConfirmation(binding, triageTask(review), decision, () => true)).resolves.toBe(outcome);
  expect(request.mock.calls.map(([, method]) => method)).toEqual(["GET", "PATCH", "GET"]);
  expect(request.mock.calls[1]?.[3]).toEqual({
    status: expectedStatus,
    description: expect.stringContaining("保存する本文\n\nConcordia 確認 approval-1 / 1970-01-01T00:00:00.000Z / local-admin"),
  });
  if (choice.note) expect(current.description).toContain(choice.note);
});

it("does not update the changed revision or begin writing after stop", async () => {
  const request = vi.fn(async () => ({ task: review }));
  const client = new ActioWorkflowClient({ request } as unknown as ActioTransport);
  const decision = { action: "confirmed", note: "", id: "approval-1", actor: "local-admin", at: 0 } as const;
  await expect(client.recordConfirmation(binding, triageTask({ ...review, description: "別の版" }), decision, () => true))
    .resolves.toBe("changed");
  await expect(client.recordConfirmation(binding, triageTask(review), decision, () => false)).resolves.toBe("unknown");
  expect(request).toHaveBeenCalledTimes(2);
});
