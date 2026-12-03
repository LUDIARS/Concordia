import { createHash } from "node:crypto";
import type { ActioBinding } from "./actio-binding.js";
import type { ActioWorkflowTask } from "./actio-task-client.js";
import { taskTeamInScope } from "./actio-team-selection.js";
import { TaskPrEvidence } from "./pr-evidence.js";
import { taskSessionMetadata } from "./session-metadata.js";

export function isTriageTaskInScope(binding: ActioBinding, task: ActioWorkflowTask): boolean {
  return task.projectId === binding.projectId && task.ownerId === binding.ownerId
    && taskTeamInScope(binding, task.teamId);
}

export function triageTask(task: ActioWorkflowTask): import("./triage-policy.js").TriageTask {
  // The include=description response must include the body. Otherwise a duplicate or
  // cancellation could be based on a lossy summary.
  if (task.description === undefined) throw new Error("Actio triage task description missing");
  const body = task.description ?? "";
  const prs = TaskPrEvidence.array().safeParse(task.pluginPayload?.pull_requests ?? []);
  const references = prs.success ? prs.data.map(pr => pr.url ?? `${pr.repository} #${pr.number}`) : [];
  const links = body.match(/https:\/\/github\.com\/[\w.-]+\/[\w.-]+\/pull\/\d+/gu) ?? [];
  const titlePr = /^\[確認\]\s+([\w./-]+)\s+#(\d+)/u.exec(task.title);
  const working = Boolean(taskSessionMetadata(task.pluginPayload).working_session_id);
  const revision = createHash("sha256").update(JSON.stringify([
    task.id, task.title, body, task.teamId, task.source, task.sourceRef, task.updatedAt, task.priority,
    task.assigneeId, task.pluginPayload,
  ])).digest("hex");
  return { id: task.id, title: task.title, body, source: task.source, team: task.teamId, status: task.status,
    createdAt: task.createdAt, lastChanged: task.updatedAt ?? task.createdAt, working, revision,
    prs: [...new Set([...references, ...links, ...(titlePr && !references.length && !links.length ? [`${titlePr[1]} #${titlePr[2]}`] : [])])] };
}
