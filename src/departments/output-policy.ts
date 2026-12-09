/**
 * 部署の出力方針 (思考・状態カード・セッション情報表示・コスト報告) を、
 * 全体設定と合わせて「出すか」に解決する。
 *
 * inherit は全体設定に従う。 部署に属さないセッションも全体設定に従う (従来どおり)。
 *
 * @implements spec/feature/departments.md §9.4
 * @implements SPEC-DEPT-OUTPUT
 */

import { parseDepartmentSettings, type DepartmentOutputItem, type DepartmentOutputMode, type DepartmentOutputPolicy } from "./settings.js";
import type { Awaitable } from "../shared/awaitable.js";

export function effectiveDepartmentOutput(output: DepartmentOutputPolicy, identity: DepartmentOutputIdentity,
  global: Partial<Record<DepartmentOutputItem, boolean>> = { thinking: false }): Record<DepartmentOutputItem, boolean> {
  return Object.fromEntries(Object.entries(output).map(([key, mode]) =>
    [key, isOutputEnabled(departmentOutputMode(mode, key as DepartmentOutputItem, identity), global[key as DepartmentOutputItem] ?? true)])) as Record<DepartmentOutputItem, boolean>;
}

export function isOutputEnabled(mode: DepartmentOutputMode, globalEnabled: boolean): boolean {
  if (mode === "on") return true;
  if (mode === "off") return false;
  return globalEnabled;
}

export interface DepartmentOutputIdentity { subsidiary_id: string | null; slug: string }

/**
 * Company defaults share the resolution boundary used by workplace UI (#2329).
 * @implements SPEC-CONSULTATION-TURN-STATUS
 */
export function departmentOutputMode(mode: DepartmentOutputMode, item: DepartmentOutputItem, identity?: DepartmentOutputIdentity | null): DepartmentOutputMode {
  if (mode !== "inherit" || !identity?.subsidiary_id || !["general", "general-affairs"].includes(identity.slug)) return mode;
  return (["thinking", "intermediate", "inject_transcript", "context_usage"] as string[]).includes(item) ? "off" : mode;
}

export interface SessionOutputPorts {
  /** セッションの所属部署。 セッションが無い・未配属は null。 */
  sessionDepartmentId(sessionId: string): Awaitable<string | null>;
  /** 部署の settings_json。 部署が無ければ null。 */
  departmentSettingsJson(departmentId: string): Awaitable<string | null>;
  departmentIdentity?(departmentId: string): Awaitable<DepartmentOutputIdentity | null>;
  /** 保存済み設定が壊れていたときの通知 (全体設定へ倒したことを観測可能にする)。 */
  onBrokenSettings?(departmentId: string): void;
}

export async function resolveSessionOutputMode(
  ports: SessionOutputPorts,
  sessionId: string,
  item: DepartmentOutputItem,
): Promise<DepartmentOutputMode> {
  const departmentId = await ports.sessionDepartmentId(sessionId);
  if (!departmentId) return "inherit";
  const settingsJson = await ports.departmentSettingsJson(departmentId);
  if (settingsJson === null) return "inherit";
  const identity = await ports.departmentIdentity?.(departmentId);
  try {
    return departmentOutputMode(parseDepartmentSettings(settingsJson).output[item], item, identity);
  } catch {
    // 出力方針は表示の出し分けだけで、 起動や権限には効かない。 壊れた行で中継を
    // 止めるより全体設定に従わせ、 その事実を通知側で記録する。
    ports.onBrokenSettings?.(departmentId);
    return "inherit";
  }
}

/**
 * チャット面へ流す発言の方針 (途中の発言・Cc の指令の転記)。 Slack はこれで Discord と同じ出し分けをする
 * (Discord bot は同じ規則を自前の resolve で組み立てる)。
 */
export async function resolveRelayOutputPolicy(ports: SessionOutputPorts, sessionId: string): Promise<{ intermediate: boolean; injectTranscript: boolean }> {
  return {
    intermediate: isOutputEnabled(await resolveSessionOutputMode(ports, sessionId, "intermediate"), true),
    injectTranscript: isOutputEnabled(await resolveSessionOutputMode(ports, sessionId, "inject_transcript"), true),
  };
}
