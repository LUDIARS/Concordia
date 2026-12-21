/**
 * Concordia 本人の入口 (`/v1/owner-entry/*`) のドメインポリシー純関数。
 *
 * - 起動セッションに焼く入口識別キー `owner_entry` (保護メタデータ。HTTP からの直接書き込み禁止)。
 * - 選択肢 (`GET /v1/owner-entry/options`) と追加指示先 (`POST /v1/owner-entry/session-inputs`) を
 *   active な持ち主本人のセッション (`isOwnerPersonalSession`) のみに厳格に絞る (CC-UL-INV-14)。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 */

import type { ProjectCodeRow } from "../db/project-codes-repo.js";
import { LAUNCH_COMMANDERS } from "../launch-proposals/proposal-domain.js";
import { isOwnerPersonalSession } from "../personal-contract/delegation-origin.js";
import type { OwnerPersonalSessionOptions } from "../personal-contract/delegation-origin.js";
import type { SessionRow } from "../shared/types.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:89b5e7f1 */
import augurContract_8f9c9da2 from './owner-entry-sessions.contract.js'; /* augur-inject:contract-predicate:c58c64ce */
import augurContract_ca5bd885 from './owner-entry-target.contract.js'; /* augur-inject:contract-predicate:39e9f54b */

/** 起動したセッションの metadata に本人の入口種別を残す保護キー。 */
export const OWNER_ENTRY_METADATA_KEY = "owner_entry";

/** 本人のウィジェット入口のメタデータ値。 */
export const OWNER_ENTRY_WIDGET = "widget" as const;

/** 本人のリモート MCP 入口のメタデータ値 (段 9)。 */
export const OWNER_ENTRY_REMOTE_MCP = "remote-mcp" as const;

export const OWNER_ENTRY_KINDS = [OWNER_ENTRY_WIDGET, OWNER_ENTRY_REMOTE_MCP] as const;
export type OwnerEntryKind = (typeof OWNER_ENTRY_KINDS)[number];

/** 本人の入口から選べる司令塔の一覧。 */
export const OWNER_ENTRY_COMMANDERS = LAUNCH_COMMANDERS;

export type OwnerEntrySessionCandidate = Pick<
  SessionRow,
  "id" | "provider" | "repo_path" | "branch" | "status" | "current_task" | "metadata"
>;

export interface OwnerEntrySessionOption {
  readonly session_id: string;
  readonly project: string;
  readonly title: string;
  readonly provider: string;
  readonly branch: string | null;
}

export type OwnerEntrySessionTargetDecision =
  | { readonly ok: true }
  | { readonly ok: false; readonly status: 403 | 404 | 409; readonly error: string };

function readSessionTitleFromMetadata(metadata: string | null): string | null {
  if (!metadata) return null;
  try {
    const parsed = JSON.parse(metadata) as Record<string, unknown>;
    if (!parsed || typeof parsed !== "object" || Array.isArray(parsed)) return null;
    for (const key of ["title", "window_title", "prompt_title"]) {
      const value = parsed[key];
      if (typeof value === "string" && value.trim()) return value.trim();
    }
    return null;
  } catch {
    return null;
  }
}

export function resolveOwnerEntrySessionTitle(session: Pick<SessionRow, "id" | "current_task" | "metadata">): string {
  const task = session.current_task?.trim();
  if (task) return task.slice(0, 120);
  const metaTitle = readSessionTitleFromMetadata(session.metadata);
  if (metaTitle) return metaTitle.slice(0, 120);
  return session.id;
}

/**
 * active な持ち主本人のセッションだけを options 一覧として返す純関数 (CC-UL-INV-14)。
 * 子会社 (`subsidiary_id`)・相談 API (`consult_api`)・別アカウント (`account="separate"`)・
 * 非 self の `launch_origin`・非 active セッションはすべて除外する。
 * 秘密の強制が ON (`requireExplicitSelf: true`) のときは、起点の記録が無いセッションも除外する (段 6)。
 */
export function selectOwnerEntrySessionOptions(
  sessions: readonly OwnerEntrySessionCandidate[],
  projectCodeForRepo: (repoPath: string, metadata: string | null) => string,
  options?: OwnerPersonalSessionOptions,
): OwnerEntrySessionOption[] {
  const out: OwnerEntrySessionOption[] = [];
  for (const session of sessions) {
    if (session.status !== "active") continue;
    if (!isOwnerPersonalSession(session.metadata, options)) continue;
    out.push({
      session_id: session.id,
      project: projectCodeForRepo(session.repo_path, session.metadata),
      title: resolveOwnerEntrySessionTitle(session),
      provider: session.provider,
      branch: session.branch,
    });
  }
  return out;
}
// @ts-expect-error augur-inject
selectOwnerEntrySessionOptions = contract(selectOwnerEntrySessionOptions, { ...augurContract_8f9c9da2, contractId: 'owner-widget-entry-C-2204', mode: 'observe', sample: 1, where: 'src/owner-widget-entry/owner-entry-policy.ts:73', rule: 'contract-wrap', id: '8f9c9da2' }); /* augur-inject:contract-wrap:8f9c9da2 */

/**
 * `POST /v1/owner-entry/session-inputs` の送信先セッションが許可されるか判定する純関数 (CC-UL-INV-14)。
 * 秘密の強制が ON (`requireExplicitSelf: true`) のときは、起点の記録が無いセッションを断る (段 6)。
 */
export function validateOwnerEntrySessionTarget(
  session: Pick<SessionRow, "status" | "metadata"> | null | undefined,
  options?: OwnerPersonalSessionOptions,
): OwnerEntrySessionTargetDecision {
  if (!session) {
    return { ok: false, status: 404, error: "session_not_found" };
  }
  if (session.status !== "active") {
    return { ok: false, status: 409, error: "session_not_active" };
  }
  if (!isOwnerPersonalSession(session.metadata, options)) {
    return { ok: false, status: 403, error: "session_not_owner_personal" };
  }
  return { ok: true };
}
// @ts-expect-error augur-inject
validateOwnerEntrySessionTarget = contract(validateOwnerEntrySessionTarget, { ...augurContract_ca5bd885, contractId: 'owner-widget-entry-C-2205', mode: 'observe', sample: 1, where: 'src/owner-widget-entry/owner-entry-policy.ts:95', rule: 'contract-wrap', id: 'ca5bd885' }); /* augur-inject:contract-wrap:ca5bd885 */

/** プロジェクトコードまたはプロジェクト名から登録済み行を解決する。 */
export function resolveProjectCodeRow(
  rawProject: string,
  rows: readonly ProjectCodeRow[],
): ProjectCodeRow | null {
  const trimmed = rawProject.trim();
  if (!trimmed) return null;
  const exactCode = rows.find((row) => row.code === trimmed);
  if (exactCode) return exactCode;
  const lower = trimmed.toLowerCase();
  const ciCode = rows.find((row) => row.code.toLowerCase() === lower);
  if (ciCode) return ciCode;
  const ciProject = rows.find((row) => row.project.toLowerCase() === lower);
  return ciProject ?? null;
}

/** タスク種類が実装 (実装カード `owner-task` を同時作成する対象) か。 */
export function isImplementationTaskKind(kind: string): boolean {
  const normalized = kind.trim().toLowerCase();
  return normalized === "実装" || normalized === "implement" || normalized === "implementation" || normalized === "feature";
}

/** 指示文の先頭行から実装提案の題名を組み立てる。 */
export function deriveInstructionTitle(text: string): string {
  const firstLine = text
    .split(/\r?\n/)
    .map((line) => line.trim())
    .find((line) => line.length > 0) ?? text.trim();
  return firstLine.slice(0, 120);
}
