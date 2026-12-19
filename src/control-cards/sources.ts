/**
 * カードの出所を読む adapter (実装メモ 5)。出所の正本は変えず、読むだけ。
 * 出所ごとに読み取りを分け、1 つが読めなくても他は同期する。読めなかった出所は readable=false で返す (CC-V5-INV-03)。
 * 人間依頼 (human-command) は DB に記録が無いのでここでは読まない (human-command-cards.ts)。
 *
 * @implements spec/feature/control-cards.md — 出所
 */
import type { DbQueryable } from "../db/port/types.js";
import { readHumanWait } from "../control/human-wait.js";
import {
  askCardItems,
  confirmPendingItems,
  directorBlockedItems,
  githubIssueApprovalItems,
  inquiryAskHumanItems,
  type InboxItem,
} from "../inbox/read-model.js";
import { pendingPlans } from "../inbox/pending-plans.js";
import type { DeskRequest } from "../desk/desk-request-policy.js";
import type { CardSourceItem, CardSourceKind } from "./card-domain.js";
import type { SourceReading } from "./card-sync-policy.js";
import { normalizeHumanAction } from "./human-action.js";
import type { Awaitable } from "../shared/awaitable.js";
import type { LaunchProposalKind } from "../launch-proposals/proposal-domain.js";

const PROPOSAL_SOURCE_MAPPINGS: ReadonlyArray<readonly [LaunchProposalKind, CardSourceKind]> = [
  ["owner-task", "owner-task"],
  ["kaizen-fix", "kaizen-proposal"],
  ["agent-request", "agent-proposal"],
];

const PROPOSAL_HUMAN_ACTION = "実装カードで工程を選んで実行または見送りする";

type ReaderOutput = CardSourceItem[] | { items: CardSourceItem[]; resolvedKeys?: ReadonlySet<string> };

export interface CardSourcePorts {
  /** セッションのプロジェクト (project code)。分からなければ null。 */
  projectOf: (sessionId: string) => Awaitable<string | null>;
  /** Web 画面のパスを開ける URL にする。 */
  webUrl: (path: string) => string;
  deskIssues?: () => Promise<DeskRequest[]>;
  /** active なセッションの id と metadata (人間待ちの出所)。口から読む。 */
  activeSessions: () => Promise<ReadonlyArray<{ id: string; metadata: string | null }>>;
}

function inboxLink(item: InboxItem): string {
  if (item.kind === "director-blocked") return "/director";
  if (item.sessionId && (item.kind === "ask-card" || item.kind === "inquiry-ask-human")) return `/sessions/${item.sessionId}`;
  return "/inbox";
}

export function createCardSources(db: DbQueryable, ports: CardSourcePorts) {
  const fromInbox = (kind: CardSourceKind, read: () => Promise<InboxItem[]>) => async (): Promise<CardSourceItem[]> => Promise.all((await read()).map(async (item) => ({
    source_kind: kind,
    source_key: item.key,
    summary: item.summary,
    human_action: normalizeHumanAction(item.humanAction),
    raised_at: item.raisedAt,
    session_id: item.sessionId ?? null,
    project: item.sessionId ? await ports.projectOf(item.sessionId) : null,
    link: ports.webUrl(inboxLink(item)),
  })));

  const readers: Array<[CardSourceKind, () => Awaitable<ReaderOutput>]> = [
    ["ask-card", fromInbox("ask-card", () => askCardItems(db))],
    ["inquiry-ask-human", fromInbox("inquiry-ask-human", () => inquiryAskHumanItems(db))],
    ["director-blocked", fromInbox("director-blocked", () => directorBlockedItems(db))],
    ["confirm-pending", fromInbox("confirm-pending", () => confirmPendingItems(db))],
    ["github-issue-approval", fromInbox("github-issue-approval", () => githubIssueApprovalItems(db))],
    ["design-plan-approval", async () => Promise.all((await pendingPlans(db)).map(async (plan) => ({
      source_kind: "design-plan-approval" as const,
      source_key: `design-plan-approval:${plan.id}`,
      summary: `Design plan v${plan.version}: ${plan.title}`,
      raised_at: plan.raisedAt,
      session_id: plan.sessionId ?? null,
      project: plan.sessionId ? await ports.projectOf(plan.sessionId) : null,
      link: ports.webUrl("/inbox"),
    })))],
    ["human-wait", async () => {
      const items: CardSourceItem[] = [];
      for (const row of await ports.activeSessions()) {
        const wait = readHumanWait(row.metadata);
        if (wait) items.push({
          source_kind: "human-wait" as const, source_key: `human-wait:${row.id}:${wait.since}`,
          summary: `人間待ち: ${wait.summary}`, human_action: normalizeHumanAction(wait.human_action),
          raised_at: wait.since < 1e12 ? wait.since * 1000 : wait.since,
          session_id: row.id, project: await ports.projectOf(row.id), link: ports.webUrl(`/sessions/${row.id}`),
        });
      }
      return items;
    }],
    ["management-waiting-human", async () => (await db.query<{ id: string; kind: string; project_code: string; purpose: string; session_id: string | null; updated_at: number }>("SELECT id, kind, project_code, purpose, session_id, updated_at FROM management_requests WHERE state = 'waiting_human' ORDER BY updated_at ASC"))
      .map((row) => ({
        source_kind: "management-waiting-human" as const, source_key: `management:${row.id}`,
        summary: `CDGD ${row.kind} の人間判断待ち: ${row.purpose}`, raised_at: row.updated_at,
        session_id: row.session_id, project: row.project_code, link: ports.webUrl("/management"),
      }))],
    ["session-unresponsive", async () => (await db.query<{ session_id: string; project: string; status_reason: string | null; classified_at: number | null }>("SELECT session_id, project, status_reason, classified_at FROM control_progress_board WHERE status = 'unresponsive'"))
      .map((row) => ({
        source_kind: "session-unresponsive" as const, source_key: `unresponsive:${row.session_id}`,
        summary: `応答なし: ${row.status_reason ?? "追加指示に反応がありません"}`,
        // 進捗ボードの時刻は秒 (実装メモ 5)。
        raised_at: (row.classified_at ?? 0) * 1000,
        session_id: row.session_id, project: row.project, link: ports.webUrl(`/sessions/${row.session_id}`),
      }))],
  ];
  for (const [proposalKind, cardKind] of PROPOSAL_SOURCE_MAPPINGS) {
    readers.push([cardKind, async () => {
      const rows = await db.query<{
        source_key: string;
        project: string | null;
        title: string;
        state: string;
        created_at: number | string;
      }>(
        "SELECT source_key, project, title, state, created_at FROM launch_proposals WHERE kind = ? ORDER BY created_at ASC",
        [proposalKind],
      );
      const items: CardSourceItem[] = [];
      const resolvedKeys = new Set<string>();
      for (const row of rows) {
        if (row.state === "pending") {
          items.push({
            source_kind: cardKind,
            source_key: row.source_key,
            summary: row.title,
            human_action: PROPOSAL_HUMAN_ACTION,
            raised_at: Number(row.created_at),
            session_id: null,
            project: row.project,
            link: ports.webUrl("/control"),
          });
        } else {
          resolvedKeys.add(row.source_key);
        }
      }
      return { items, resolvedKeys };
    }]);
  }
  if (ports.deskIssues) {
    const readIssues = ports.deskIssues;
    for (const kind of ["desk-project-selection", "desk-routing-issue"] as const) {
      readers.push([kind, async () => (await readIssues())
        .filter((row) => (kind === "desk-project-selection") === (row.routing_issue === "project"))
        .map((row) => ({
          source_kind: kind, source_key: `desk:${row.id}`, session_id: null,
          summary: row.error ?? "依頼の状況を確認する", project: row.project_code ?? null,
          raised_at: row.created_at, link: ports.webUrl(`/desk?request=${encodeURIComponent(row.id)}`),
        }))]);
    }
  }

  return {
    async read(): Promise<SourceReading[]> {
      const readings: SourceReading[] = [];
      for (const [kind, read] of readers) {
        try {
          const out = await read();
          if (Array.isArray(out)) {
            readings.push({ kind, readable: true, items: out });
          } else {
            readings.push({ kind, readable: true, items: out.items, ...(out.resolvedKeys ? { resolvedKeys: out.resolvedKeys } : {}) });
          }
        } catch (error) {
          readings.push({ kind, readable: false, error: error instanceof Error ? error.message : String(error) });
        }
      }
      return readings;
    },
  };
}

export type CardSources = ReturnType<typeof createCardSources>;
