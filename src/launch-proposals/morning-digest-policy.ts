/**
 * 朝のまとめ (定時ダイジェスト) の業務判断と文面生成 (純関数)。
 *
 * - 決まった時刻 (設定、既定 8 時) に pending の提案を 1 通へまとめて管制チャンネルへ出す。
 * - 0 件なら出さない。
 * - 深夜帯 (`isQuietHours`) は出さない。
 * - 同じローカル日付 (`YYYY-MM-DD`) には 2 回出さない。
 * - メンションと既知の秘密情報の形式を無害化し、管制チャンネルの長さ上限に収める。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md — 朝のカード
 */
import { redactSecrets } from "../shared/redact-secrets.js";
import {
  LAUNCH_PROPOSAL_KINDS,
  type LaunchProposal,
  type LaunchProposalKind,
} from "./proposal-domain.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:ddc7c143 */
import augurContract_9064cbaa from './morning-digest-decide.contract.js'; /* augur-inject:contract-predicate:a69503f7 */
import augurContract_d3c7049d from './morning-digest-render.contract.js'; /* augur-inject:contract-predicate:4a6195d0 */

/** 朝のまとめの既定配信時刻 (ローカル 8 時)。設定 `launch_proposals.morning_digest_hour` で変更可能。 */
export const DEFAULT_MORNING_DIGEST_HOUR = 8;
export const MIN_MORNING_DIGEST_HOUR = 0;
export const MAX_MORNING_DIGEST_HOUR = 23;

/** DB 設定キー (`src/config/settings/definitions/session.ts` に登録)。 */
export const LAUNCH_PROPOSALS_MORNING_DIGEST_HOUR_DB_KEY = "admin.launch_proposals_morning_digest_hour";

/** 最終送信日 (ローカル YYYY-MM-DD) を保存する永続 KV キー (設定画面の公開項目ではない内部状態)。 */
export const MORNING_DIGEST_LAST_SENT_DATE_KEY = "launch_proposals.morning_digest_last_sent_date";

export const MORNING_DIGEST_MAX_ITEMS_PER_KIND = 5;
export const MORNING_DIGEST_TITLE_MAX_CHARS = 80;
// The control-channel adapter clips at 1900 UTF-16 code units.
const MORNING_DIGEST_MAX_CHARS = 1900;

const KIND_LABELS: Record<LaunchProposalKind, string> = {
  "owner-task": "本人のタスク",
  "kaizen-fix": "カイゼン",
  "agent-request": "出し手の依頼",
};

export interface MorningDigestDecisionInput {
  readonly nowMs: number;
  readonly digestHour: number;
  readonly pendingCount: number;
  readonly lastSentDate: string | null;
  readonly quiet: boolean;
}

export type MorningDigestDecision =
  | { readonly kind: "send"; readonly dateKey: string }
  | {
      readonly kind: "skip";
      readonly reason: "quiet_hours" | "already_sent_today" | "before_hour" | "no_proposals";
    };

export interface RenderMorningDigestInput {
  readonly proposals: ReadonlyArray<Pick<LaunchProposal, "kind" | "title">>;
  readonly counts?: Readonly<Partial<Record<LaunchProposalKind, number>>>;
  readonly dateKey: string;
  readonly controlUrl: string;
}

export function normalizeMorningDigestHour(raw: unknown): number {
  const num = typeof raw === "number" ? raw
    : typeof raw === "string" && /^\d+$/.test(raw.trim()) ? Number(raw) : NaN;
  if (!Number.isFinite(num) || !Number.isInteger(num)) return DEFAULT_MORNING_DIGEST_HOUR;
  if (num < MIN_MORNING_DIGEST_HOUR || num > MAX_MORNING_DIGEST_HOUR) return DEFAULT_MORNING_DIGEST_HOUR;
  return num;
}

/** ローカル時刻の YYYY-MM-DD キーを返す (`isQuietHours` と同じくサーバのローカル時刻基準)。 */
export function formatLocalDateKey(nowMs: number): string {
  const date = new Date(nowMs);
  const yyyy = String(date.getFullYear()).padStart(4, "0");
  const mm = String(date.getMonth() + 1).padStart(2, "0");
  const dd = String(date.getDate()).padStart(2, "0");
  return `${yyyy}-${mm}-${dd}`;
}

export function decideMorningDigest(input: MorningDigestDecisionInput): MorningDigestDecision {
  if (input.quiet) {
    return { kind: "skip", reason: "quiet_hours" };
  }
  const todayKey = formatLocalDateKey(input.nowMs);
  if (input.lastSentDate === todayKey) {
    return { kind: "skip", reason: "already_sent_today" };
  }
  const hour = normalizeMorningDigestHour(input.digestHour);
  if (new Date(input.nowMs).getHours() < hour) {
    return { kind: "skip", reason: "before_hour" };
  }
  if (input.pendingCount <= 0) {
    return { kind: "skip", reason: "no_proposals" };
  }
  return { kind: "send", dateKey: todayKey };
}
// @ts-expect-error augur-inject
decideMorningDigest = contract(decideMorningDigest, { ...augurContract_9064cbaa, contractId: 'morning-digest-C-2401', mode: 'observe', sample: 1, where: 'src/launch-proposals/morning-digest-policy.ts:77', rule: 'contract-wrap', id: '9064cbaa' }); /* augur-inject:contract-wrap:9064cbaa */

function clipOneLine(text: string, maxChars: number): string {
  const flat = String(text ?? "").replace(/\s+/g, " ").trim();
  const chars = Array.from(flat);
  return chars.length > maxChars ? `${chars.slice(0, maxChars - 1).join("")}…` : flat;
}

/** 本文中の Discord メンション (`@everyone` / `@here` / `<@id>` / `<@!id>` / `<@&id>`) を無効化する。 */
function neutralizeMorningDigestMentions(text: string): string {
  return text
    .replace(/@(everyone|here)\b/gi, "@\u200B$1")
    .replace(/<@[!&]?(\d+)>/g, "@\u200B$1");
}

function sanitizeField(text: string, maxChars: number): string {
  const safe = clipOneLine(neutralizeMorningDigestMentions(redactSecrets(text)), maxChars);
  return safe ? `\`${safe.replace(/`/g, "ˋ")}\`` : "";
}

function safeControlLink(raw: string): string | null {
  const url = URL.parse(raw.trim());
  if (!url || (url.protocol !== "https:" && url.protocol !== "http:") || url.username || url.password
    || url.pathname !== "/control" || url.search || url.hash || url.href.length > 512) return null;
  return url.href;
}

/** pending の提案を種類ごとの件数・要旨・Web `/control` 案内付きで 1 通にまとめる。 */
export function renderMorningDigest(input: RenderMorningDigestInput): string {
  const grouped = new Map<LaunchProposalKind, Array<Pick<LaunchProposal, "kind" | "title">>>();
  for (const kind of LAUNCH_PROPOSAL_KINDS) grouped.set(kind, []);
  for (const proposal of input.proposals) {
    grouped.get(proposal.kind)?.push(proposal);
  }

  const countFor = (kind: LaunchProposalKind) => input.counts?.[kind] ?? grouped.get(kind)!.length;
  const total = LAUNCH_PROPOSAL_KINDS.reduce((sum, kind) => sum + countFor(kind), 0);
  const counts = LAUNCH_PROPOSAL_KINDS
    .map((kind) => `${KIND_LABELS[kind]}: ${countFor(kind)} 件`)
    .join(" / ");
  const headerLines = [
    `☀️ 朝の確認 (${input.dateKey}) — 確認待ちの提案 ${total} 件`,
    counts,
  ];
  const safeControlUrl = safeControlLink(input.controlUrl);
  const footerLine = safeControlUrl
    ? `Web で確認・実行・見送り: <${safeControlUrl}>`
    : "Web の /control から確認・実行・見送りできます。";

  const bodyLines: string[] = [];
  for (const kind of LAUNCH_PROPOSAL_KINDS) {
    const items = grouped.get(kind)!;
    if (items.length === 0) continue;
    const count = countFor(kind);
    bodyLines.push(`【${KIND_LABELS[kind]} (${count} 件)】`);
    const visible = items.slice(0, MORNING_DIGEST_MAX_ITEMS_PER_KIND);
    for (const item of visible) {
      bodyLines.push(`- ${sanitizeField(item.title, MORNING_DIGEST_TITLE_MAX_CHARS)}`);
    }
    if (count > visible.length) {
      bodyLines.push(`- …ほか ${count - visible.length} 件`);
    }
  }

  const assemble = (lines: readonly string[]): string =>
    neutralizeMorningDigestMentions([...headerLines, ...lines, footerLine].join("\n"));

  const kept: string[] = [];
  for (const line of bodyLines) {
    const candidate = assemble([...kept, line]);
    if (candidate.length > MORNING_DIGEST_MAX_CHARS) {
      const truncated = assemble([...kept, "…(残りは Web /control で確認してください)"]);
      return truncated.length <= MORNING_DIGEST_MAX_CHARS ? truncated : assemble(kept);
    }
    kept.push(line);
  }
  return assemble(kept);
}
// @ts-expect-error augur-inject
renderMorningDigest = contract(renderMorningDigest, { ...augurContract_d3c7049d, contractId: 'morning-digest-C-2402', mode: 'observe', sample: 1, where: 'src/launch-proposals/morning-digest-policy.ts:113', rule: 'contract-wrap', id: 'd3c7049d' }); /* augur-inject:contract-wrap:d3c7049d */
