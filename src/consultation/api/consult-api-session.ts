/**
 * API で動かす相談のセッションを Cc 自身が登録する (application)。
 *
 * CLI の相談は Lictor が `POST /v1/sessions` で登録していた。 API の相談はプロセスを持たないので、 Cc が行を作り、
 * Lictor の登録と同じ metadata (依頼者・相談のチャンネル・子会社・初回指示) を焼いて `session.started` を出す。
 * Discord の相談部屋への結び付け (bot.ts の session.started) はこの印でそのまま動く。
 * provider は `consult-api` (Lictor の登録 StartSchema では名乗れない)。
 * 依頼者 (受付の控えで確かめた人) と受ける範囲 (本社・子会社) は `consult_api` の印に入れる。 この印は Cc だけが書き、
 * PATCH /v1/sessions/:id/metadata では変えられない (api/sessions/shared.ts)。 続きの発言を通す判定 (D8) はこの印を見る。
 * 初回指示の全文 (`discord_startup_task`。 相談部屋に依頼として写す) は transcript と同じ保存期間で消す (sweeper)。
 * 組織キー予算の人と会社 (`consult_api.org_budget`。 生の ID ではなく予算の人の行の ID) も同じ印に入れ、 同時セッション数を数える。
 * 依頼者の生の ID (`consult_api.requester`・`discord_requester_user_id`) は、 終わったセッションから個人のメタデータの
 * 保存期間 (180 日、 spec org-key-budget §10.3) で落とす (retention の consult-api-requester-ids)。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §6
 */
import { randomUUID } from "node:crypto";
import { hostname } from "node:os";
import type { SessionsRepo } from "../../db/sessions-repo.js";
import type { ConcordiaEvent } from "../../events.js";
import type { ConsultApiTarget } from "./consult-api-model.js";
import type { ConsultOrgBudgetMark } from "./consult-api-budget.js";

export const CONSULT_API_PROVIDER = "consult-api" as const;
/** metadata に残す、 相談を動かす API の印 (vendor・モデルの表示と、 再起動後の呼び出し先の復元に使う)。 */
export const CONSULT_API_METADATA_KEY = "consult_api";

export interface ConsultApiSessionMetadata {
  vendor: ConsultApiTarget["vendor"];
  model: string;
  effort: string;
  /** 受ける範囲 (consult-api-requester.ts)。 子会社の相談では Web 取得を渡さない。 */
  scope: "head-office" | "subsidiary";
  /** 受付の控えで確かめた依頼者。 */
  requester: { platform: "discord" | "slack"; id: string } | null;
}

export interface ConsultApiSessionInput {
  cwd: string;
  target: ConsultApiTarget;
  scope: ConsultApiSessionMetadata["scope"];
  requester: ConsultApiSessionMetadata["requester"];
  subsidiaryId: string | null;
  departmentId: string | null;
  requesterDiscordUserId: string | null;
  sourceDiscordGuildId: string | null;
  sourceDiscordChannelId: string | null;
  /** 初回指示 (Discord の相談部屋に依頼として写す)。 */
  startupTaskText: string | null;
  /** 起動前の判定で決めた予算の人と会社。 */
  orgBudget?: ConsultOrgBudgetMark | null;
}

export interface ConsultApiSessionPorts {
  repo: Pick<SessionsRepo, "insertSession" | "appendEvent">;
  emit(event: ConcordiaEvent): void;
  nowSec?: () => number;
  newId?: () => string;
}

/** 登録する metadata (純関数)。 */
export function consultApiSessionMetadata(input: ConsultApiSessionInput): Record<string, unknown> {
  const consult: ConsultApiSessionMetadata = {
    vendor: input.target.vendor, model: input.target.model, effort: input.target.effort, scope: input.scope, requester: input.requester,
  };
  return {
    [CONSULT_API_METADATA_KEY]: input.orgBudget ? { ...consult, org_budget: input.orgBudget } : consult,
    model: input.target.model,
    effort: input.target.effort,
    ...(input.subsidiaryId ? { subsidiary_id: input.subsidiaryId } : {}),
    ...(input.requesterDiscordUserId ? { discord_requester_user_id: input.requesterDiscordUserId } : {}),
    ...(input.sourceDiscordGuildId ? { discord_source_guild_id: input.sourceDiscordGuildId } : {}),
    ...(input.sourceDiscordChannelId ? { discord_source_channel_id: input.sourceDiscordChannelId } : {}),
    ...(input.startupTaskText?.trim() ? { discord_startup_task: input.startupTaskText.trim() } : {}),
  };
}

/** metadata から API の印を読む。 無い・壊れていれば null。 */
export function readConsultApiMetadata(metadata: string | null | undefined): ConsultApiSessionMetadata | null {
  if (!metadata) return null;
  try {
    const value = (JSON.parse(metadata) as Record<string, unknown> | null)?.[CONSULT_API_METADATA_KEY];
    if (!value || typeof value !== "object") return null;
    const v = value as Record<string, unknown>;
    if ((v.vendor !== "anthropic" && v.vendor !== "openai") || typeof v.model !== "string" || typeof v.effort !== "string") return null;
    const r = v.requester && typeof v.requester === "object" ? v.requester as Record<string, unknown> : null;
    const requester = r && (r.platform === "discord" || r.platform === "slack") && typeof r.id === "string" && r.id
      ? { platform: r.platform as "discord" | "slack", id: r.id } : null;
    // 範囲の印が無い・壊れているときは狭い方 (子会社と同じ扱い = Web 取得を渡さない) にする。
    return { vendor: v.vendor, model: v.model, effort: v.effort, scope: v.scope === "head-office" ? "head-office" : "subsidiary", requester };
  } catch {
    return null;
  }
}

/** metadata の子会社 (本社なら null)。 */
export function readConsultSubsidiaryId(metadata: string | null | undefined): string | null {
  if (!metadata) return null;
  try {
    const value = (JSON.parse(metadata) as Record<string, unknown> | null)?.subsidiary_id;
    return typeof value === "string" && value.trim() ? value.trim() : null;
  } catch {
    return null;
  }
}

export async function registerConsultApiSession(ports: ConsultApiSessionPorts, input: ConsultApiSessionInput): Promise<string> {
  const id = (ports.newId ?? randomUUID)();
  const now = (ports.nowSec ?? (() => Math.floor(Date.now() / 1000)))();
  await ports.repo.insertSession({
    id,
    provider: CONSULT_API_PROVIDER,
    repo_path: input.cwd,
    repo_origin: null,
    branch: null,
    host: hostname(),
    started_at: now,
    last_seen_at: now,
    transcript_path: null,
    metadata: JSON.stringify(consultApiSessionMetadata(input)),
    department_id: input.departmentId,
  });
  await ports.repo.appendEvent({
    session_id: id,
    ts: now,
    kind: "start",
    payload: { provider: CONSULT_API_PROVIDER, cwd: input.cwd, vendor: input.target.vendor, model: input.target.model },
  });
  ports.emit({ type: "session.started", session_id: id, provider: CONSULT_API_PROVIDER, repo_path: input.cwd, branch: null, ts: now });
  return id;
}
