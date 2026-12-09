import type { DelegationRunRow } from "../db/delegation-repo.js";
import type { DelegationService } from "./service.js";
import { inheritDelegationRuntime } from "./continuation-runtime.js";

/** @implements spec/feature/deterministic-teardown.md §4 */

export interface RemainingWork {
  title: string;
  note?: string;
  scope_dirs?: string[];
}

const PARTIAL_REQUEUE_PREFIX = "partial-requeue:";
export const MAX_PARTIAL_REQUEUE_DEPTH = 32;

type PartialRequeueRunRepository = Pick<
  { findRun(id: string): Promise<DelegationRunRow | null> },
  "findRun"
>;

function partialRequeueParentId(run: DelegationRunRow): string | null {
  const triggeredBy = run.triggered_by;
  if (!triggeredBy?.startsWith(PARTIAL_REQUEUE_PREFIX)) return null;
  const parentId = triggeredBy.slice(PARTIAL_REQUEUE_PREFIX.length);
  return parentId || null;
}

/** Returns the number of partial-requeue hops that led to this run. */
export async function requeueDepth(run: DelegationRunRow, repo: PartialRequeueRunRepository): Promise<number> {
  let depth = 0;
  let current: DelegationRunRow | null = run;
  while (depth < MAX_PARTIAL_REQUEUE_DEPTH) {
    const parentId = partialRequeueParentId(current);
    if (!parentId) return depth;
    depth += 1;
    current = await repo.findRun(parentId);
    if (!current) return depth;
  }
  return MAX_PARTIAL_REQUEUE_DEPTH;
}

/** Returns the first run in a partial-requeue chain, or the supplied run itself. */
export async function rootRunId(run: DelegationRunRow, repo: PartialRequeueRunRepository): Promise<string> {
  let rootId = run.id;
  let current: DelegationRunRow | null = run;
  for (let traversed = 0; traversed < MAX_PARTIAL_REQUEUE_DEPTH; traversed += 1) {
    const parentId = partialRequeueParentId(current);
    if (!parentId) return rootId;
    rootId = parentId;
    current = await repo.findRun(parentId);
    if (!current) return rootId;
  }
  return rootId;
}

function parseArgs(raw: string): Record<string, unknown> {
  try {
    const value = JSON.parse(raw) as unknown;
    return value && typeof value === "object" && !Array.isArray(value) ? value as Record<string, unknown> : {};
  } catch { return {}; }
}

/**
 * Arguments for the continuation run.
 *
 * A run whose content was sealed into Actio stores only `target_repo` and
 * `taskflow_reference` (delegation/actio-task.ts), while the template still
 * requires `task`. Re-invoking with the stored args then fails as "invalid args".
 * The continuation text becomes `task` so the template validates and the sealing
 * appends it to the same Actio task.
 */
export function continuationArgs(
  stored: Record<string, unknown>,
  continuation: string,
): { args: Record<string, unknown>; extraPrompt: string | undefined } {
  const sealed = typeof stored.taskflow_reference === "string" && typeof stored.task !== "string";
  if (!sealed) return { args: stored, extraPrompt: continuation };
  return { args: { ...stored, task: continuation }, extraPrompt: undefined };
}

export async function requeuePartialRun(input: {
  run: DelegationRunRow;
  remaining: readonly RemainingWork[];
  references?: readonly string[];
  service: DelegationService;
  resolvedAnswers?: string;
}): Promise<Awaited<ReturnType<DelegationService["invoke"]>>> {
  const remainingText = input.references?.length
    ? `Actio から必要時に取得する残作業:\n${input.references.join("\n")}`
    : input.remaining.map((item, index) => [
    `${index + 1}. ${item.title}`,
    item.note?.trim() ? `   note: ${item.note.trim()}` : "",
    item.scope_dirs?.length ? `   scope_dirs: ${item.scope_dirs.join(", ")}` : "",
  ].filter(Boolean).join("\n")).join("\n");
  const cwd = input.run.spawn_worktree_path ?? input.run.spawn_cwd ?? undefined;
  const continuation = [
    `前 run ${input.run.id} の残作業を引き継いだワンショット実行です。`,
    "以下を完了し、完了後は status API で報告してください。",
    remainingText,
    input.resolvedAnswers,
  ].filter(Boolean).join("\n\n");
  const { args, extraPrompt } = continuationArgs(parseArgs(input.run.args_json), continuation);
  return input.service.invoke({
    call_name: input.run.call_name,
    args,
    cwd,
    branch: input.run.spawn_branch ?? undefined,
    // 既存 worktree を引き継ぐ。新規 worktree を同じ branch に作ろうとしない。
    worktree: false,
    parent_session_id: input.run.parent_session_id,
    origin: "self-automation",
    triggered_by: `partial-requeue:${input.run.id}`,
    ...inheritDelegationRuntime(input.run),
    extra_prompt: extraPrompt,
  });
}
