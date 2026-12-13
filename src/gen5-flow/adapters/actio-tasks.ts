/**
 * Actio の終わっていないタスク (spec/feature/gen5-flow-status.md CC-GEN5-STATUS-05)。
 *
 * 場所と認証は既存の Actio 連携 (ActioTransport と binding の読み手) に任せる。
 * `project` に渡すのは Cc のコードではなく binding の projectId。
 */
import { z } from "zod";
import type { ActioBinding } from "../../taskflow/actio-binding.js";
import type { ActioBindingScope } from "../../taskflow/actio-binding-scope.js";
import type { ActioTransport } from "../../taskflow/actio-transport.js";
import { actioTaskPages } from "../../taskflow/actio-task-pages.js";
import { Gen5SourceFailure, type Gen5ActioTask, type Gen5ActioTaskSource } from "../application/ports.js";

export const GEN5_ACTIO_OPEN_STATUSES = "open,in_progress,blocked";
/** 1 ページ 500 件 × 2 ページ。 超えた分は読まず truncated にする。 */
export const GEN5_ACTIO_MAX_PAGES = 2;

const nullableText = z.string().nullable().optional().catch(null).transform((value) => value ?? null);

const TaskSchema = z.object({
  id: z.string().min(1),
  title: z.string(),
  status: z.string(),
  executorType: nullableText,
  sprintId: nullableText,
  updatedAt: nullableText,
}).passthrough();

type BindingReader = (scope?: ActioBindingScope) => Promise<readonly ActioBinding[]>;

/** binding を 1 つに決める (純関数)。 複数あればコードと projectId が一致するものだけ。 */
export function selectGen5ActioBinding(candidates: readonly ActioBinding[], projectCode: string): ActioBinding {
  if (candidates.length === 0) {
    throw new Gen5SourceFailure("actio_binding_missing", "このプロジェクトの Actio の紐付けがありません");
  }
  if (candidates.length === 1) return candidates[0]!;
  const exact = candidates.filter((binding) => binding.projectId === projectCode);
  if (exact.length === 1) return exact[0]!;
  throw new Gen5SourceFailure("actio_binding_ambiguous", "このプロジェクトの Actio の紐付けが 1 つに決まりません");
}

export function gen5ActioTaskQuery(binding: Pick<ActioBinding, "projectId" | "teamId">): URLSearchParams {
  const query = new URLSearchParams({ scope: "all", project: binding.projectId, status: GEN5_ACTIO_OPEN_STATUSES });
  if (binding.teamId) query.set("team_id", binding.teamId);
  return query;
}

export class ActioGen5Tasks implements Gen5ActioTaskSource {
  constructor(
    private readonly transport: Pick<ActioTransport, "request">,
    private readonly bindings: BindingReader,
    private readonly maxPages = GEN5_ACTIO_MAX_PAGES,
  ) {}

  async openTasks(projectCode: string, projectName: string): Promise<{ tasks: Gen5ActioTask[]; truncated: boolean }> {
    let candidates: readonly ActioBinding[];
    try {
      candidates = await this.bindings({ project: projectName });
    } catch (error) {
      // mergeActioProjectBindings は登録が 1 つに決まらないとき "... ambiguous" を投げる。
      if (error instanceof Error && /ambiguous|Duplicate/i.test(error.message)) {
        throw new Gen5SourceFailure("actio_binding_ambiguous", "このプロジェクトの Actio の紐付けが 1 つに決まりません");
      }
      throw new Gen5SourceFailure("actio_unavailable", "Actio のプロジェクト登録を読めませんでした");
    }
    const binding = selectGen5ActioBinding(candidates, projectCode);

    const tasks: Gen5ActioTask[] = [];
    let pages = 0;
    let truncated = false;
    try {
      const fetchPage = (path: string) => this.transport.request(binding, "GET", path);
      for await (const page of actioTaskPages(fetchPage, gen5ActioTaskQuery(binding), TaskSchema)) {
        if (pages >= this.maxPages) { truncated = true; break; }
        pages += 1;
        for (const task of page) {
          tasks.push({
            id: task.id, title: task.title, status: task.status,
            executor_type: task.executorType, sprint_id: task.sprintId, updated_at: task.updatedAt,
          });
        }
      }
    } catch {
      throw new Gen5SourceFailure("actio_unavailable", "Actio からタスクを読めませんでした");
    }
    return { tasks, truncated };
  }
}
