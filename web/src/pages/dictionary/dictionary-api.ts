/** 組織の辞書: 更新の提案 (`/v1/dictionary-proposals`) と、配っている版 (`/v1/dictionary`)。C++ 版だけの口。 */
import { ccRequest, CcError, explainError } from "../../lib/cc-request.js";

export type ProposalState = "pending" | "accepted" | "rejected";
export type ProposalKind = "skill" | "memory" | "rule" | "inject";

export interface ProposalSummary {
  id: string;
  siteId: string;
  kind: ProposalKind;
  key: string;
  baseVersion: string | null;
  currentVersion: string | null;
  outdated: boolean;
  blockedBy: string | null;
  reason: string;
  sizeBytes: number;
  state: ProposalState;
  proposedAt: string;
  decidedAt: string | null;
  decidedBy: string | null;
  note: string | null;
}
export interface ProposalDetail extends ProposalSummary {
  content: string;
  diff: { added: number; removed: number; coarse: boolean; lines: Array<{ op: "same" | "add" | "remove"; text: string }> } | null;
}

export type InstallState = "current" | "outdated" | "orphaned" | "declined" | "removed";
export interface DictionaryItem {
  kind: string;
  name: string;
  version: number;
  title: string;
  summary: string;
  executable: boolean;
  created_at: number;
  installs: Record<InstallState, number>;
}
export interface SiteInstalls {
  site_id: string;
  name: string | null;
  items: Array<{ kind: string; name: string; state: InstallState; installed_version: number | null; declined_version: number | null; declined_reason: string | null }>;
}

const PROPOSALS = "/v1/dictionary-proposals";

export const dictionaryApi = {
  proposals: (state: ProposalState | "all") => ccRequest<{ proposals: ProposalSummary[] }>(`${PROPOSALS}?state=${state}`, { admin: "saved" }),
  proposal: (id: string) => ccRequest<{ proposal: ProposalDetail }>(`${PROPOSALS}/${encodeURIComponent(id)}`, { admin: "saved" }),
  accept: (id: string, actor: string, note: string) =>
    ccRequest<{ ok: boolean }>(`${PROPOSALS}/${encodeURIComponent(id)}/accept`, { method: "POST", admin: "ask", body: withActor(actor, note ? { note } : {}) }),
  reject: (id: string, actor: string, reason: string) =>
    ccRequest<{ ok: boolean }>(`${PROPOSALS}/${encodeURIComponent(id)}/reject`, { method: "POST", admin: "ask", body: withActor(actor, { reason }) }),
  items: () => ccRequest<{ items: DictionaryItem[]; withheld: Array<{ kind: string; name: string; reason: string }> }>("/v1/dictionary", { admin: "saved" }),
  installs: () => ccRequest<{ sites: SiteInstalls[]; no_reply: Array<{ site_id: string; name: string | null }> }>("/v1/dictionary/installs", { admin: "saved" }),
};

/** サインインした人がいれば、サーバーはその人の ID を使う。名前はそうでない画面のため。 */
function withActor(actor: string, body: Record<string, string>): Record<string, string> {
  return actor ? { actor, ...body } : body;
}

const ERRORS: Record<string, string> = {
  nexus_proposals_unavailable: "この Cc では、更新の提案を使えません。",
  nexus_proposals_disabled: "更新の提案は、この Cc では切ってあります。",
  org_write_disabled: "辞書への書き込みは、この Cc では切ってあります。",
  dictionary_unavailable: "この Cc では、組織の辞書を使えません。",
  base_version_outdated: "元にした版が今の辞書と違うので、採用できません。出した人に、今の版から作り直してもらってください。",
  dictionary_kind_unavailable: "この種類は、まだ辞書に入れられません。",
  proposal_already_decided: "この提案は、もう決まっています。",
  proposal_not_found: "この提案は見られません。",
  owner_consent_required: "本人の承諾が無いので、採用できません。",
};

export function dictionaryError(error: unknown): string {
  if (error instanceof CcError && error.code === "dictionary_refused") return `辞書が受け付けませんでした${error.reason ? `: ${error.reason}` : "。"}`;
  if (error instanceof CcError && error.code === "invalid_body") {
    return error.reason?.includes("actor") ? "「決めた人」に名前を入れてください。" : `入れた内容の形が合いません${error.reason ? `: ${error.reason}` : "。"}`;
  }
  return explainError(error, ERRORS);
}

export function blockedText(blockedBy: string): string {
  return ERRORS[blockedBy] ?? `今は採用できません (${blockedBy})。`;
}

export const KIND_LABEL: Record<string, string> = {
  skill: "スキル", memory: "メモリ", rule: "ルール", inject: "差し込みの文", hook: "フック", setting: "設定", template: "委託テンプレート", tool: "道具",
};
export const STATE_LABEL: Record<ProposalState, string> = { pending: "待っている", accepted: "採用した", rejected: "断った" };
export const INSTALL_LABEL: Record<InstallState, string> = {
  current: "最新", outdated: "古い版", orphaned: "辞書から消えた物が残る", declined: "入れなかった", removed: "外した",
};
