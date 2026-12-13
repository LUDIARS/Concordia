/**
 * 採用から Actio のタスクを作る (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-05)。
 *
 * 場所と認証は既存の Actio 連携 (ActioTransport と binding の読み手)。 binding の選び方は状態の読み取り
 * (CC-GEN5-STATUS-05、 selectGen5ActioBinding) と同じ。 binding が無い・決まらないのは再試行しない失敗。
 */
import type { ActioBinding } from "../../taskflow/actio-binding.js";
import type { ActioBindingScope } from "../../taskflow/actio-binding-scope.js";
import type { ActioTransport } from "../../taskflow/actio-transport.js";
import { Gen5SourceFailure } from "../application/ports.js";
import type { Gen5ActioTaskResult, Gen5ActioTaskWriter, Gen5EnabledProject } from "../application/driver-ports.js";
import { selectGen5ActioBinding } from "./actio-tasks.js";

export const GEN5_ACTIO_SOURCE = "concordia.gen5.v1";

function taskId(body: unknown): string | null {
  if (!body || typeof body !== "object") return null;
  const task = "task" in body ? (body as { task?: unknown }).task : body;
  const id = task && typeof task === "object" ? (task as { id?: unknown }).id : null;
  return typeof id === "string" && id ? id : null;
}

export class ActioGen5TaskWriter implements Gen5ActioTaskWriter {
  constructor(
    private readonly transport: Pick<ActioTransport, "request">,
    private readonly bindings: (scope?: ActioBindingScope) => Promise<readonly ActioBinding[]>,
  ) {}

  async create(project: Gen5EnabledProject, input: { sourceRef: string; title: string; description: string }): Promise<Gen5ActioTaskResult> {
    let binding: ActioBinding;
    try {
      binding = selectGen5ActioBinding(await this.bindings({ project: project.name }), project.code);
    } catch (error) {
      if (error instanceof Gen5SourceFailure) return { ok: false, retryable: false, reason: error.message };
      return { ok: false, retryable: true, reason: "Actio のプロジェクト登録を読めませんでした" };
    }
    const assigneeId = project.config.actio_assignee
      ?? (binding.teamId && binding.authMode === "loopback" ? binding.ownerId : undefined);
    try {
      const body = await this.transport.request(binding, "POST", "/api/tasks", {
        title: input.title,
        description: input.description,
        projectId: binding.projectId,
        teamId: binding.teamId,
        ...(assigneeId ? { assigneeId } : {}),
        source: GEN5_ACTIO_SOURCE,
        sourceRef: input.sourceRef,
        executorType: "ai",
        creatorType: "ai",
        status: "open",
      });
      const id = taskId(body);
      return id ? { ok: true, taskId: id } : { ok: false, retryable: false, reason: "Actio がタスク ID を返しませんでした" };
    } catch (error) {
      const message = error instanceof Error ? error.message : "";
      // 4xx は内容の問題なので繰り返さない。 それ以外 (届かない・5xx) は再試行する。
      if (/rejected \((4\d\d)\)/u.test(message)) return { ok: false, retryable: false, reason: "Actio がタスクを受け付けませんでした" };
      return { ok: false, retryable: true, reason: "Actio に届きませんでした" };
    }
  }
}
