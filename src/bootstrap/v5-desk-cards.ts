/**
 * Cc v5 (依頼窓口・管制カード・セッションのプランと進捗) の組み立て。core.ts から 1 回だけ呼ぶ。
 * 各 runtime を作り、API・Discord・巡回へ渡す口を返す。業務判断は各ドメインに置き、ここは結線だけ。
 *
 * @implements spec/plan/2026-11-24-control-session-to-dots.md — 結線
 */
import type { DeskApiDeps } from "../api/desk.js";
import type { ControlCardsApiDeps } from "../api/control-cards.js";
import { createControlCardsRuntime, type ControlCardsRuntime } from "../control-cards/runtime.js";
import type { ControlCard } from "../control-cards/card-domain.js";
import { createSessionProgressReader } from "../control-session/session-progress-reader.js";
import { createDotsReportDispatch, type DotsReportDispatch } from "../control-session/dots-session-report-dispatch.js";
import type { ControlBoardRowWithLink } from "../control-session/session-link.js";
import type { DeskDiscordPort } from "../desk/discord-port.js";
import type { HumanCommandParser } from "../control-cards/human-command-cards.js";
import { createDeskRuntime, type DeskRuntime } from "../desk/runtime.js";
import type { InstructionService } from "../agent-instructions/instruction-service.js";
import type { InstructionEventListener } from "../agent-instructions/instruction-events.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import type { DbPort } from "../db/port/types.js";
import type { TaskStore } from "../taskflow/store.js";
import { readLinkedTaskViews, readSessionTaskLinks } from "../work/session-task-links.js";
import type { SprintDialoguesRepository } from "../sprint-dialogues/repository.js";
import type { SessionWithProgress } from "../control-session/session-progress-view.js";
import type { DeskRoutingRuntimeDeps } from "../desk/routing-runtime.js";
import type { Awaitable } from "../shared/awaitable.js";

export interface V5Deps {
  dbPort: DbPort;
  concordiaUrl: string;
  /** 人間が開く Web の起点 (公開ホストがあればそちら)。 */
  webBase: string;
  settings: { get(key: string): string | null; set(key: string, value: string): Promise<void> };
  flags: {
    controlEnabled(): boolean;
    deskEnabled(): boolean;
    deskDepartmentId(): string | null;
    dotsTriageEnabled(): boolean;
    dotsSessionReportEnabled(): boolean;
    dotsSessionReportIntervalMinutes(): number;
  };
  departmentExists: (id: string) => Promise<boolean>;
  isCostBlocked: () => boolean;
  workspaceRoot: () => string;
  writePrompt: (text: string) => Promise<string>;
  projectOf: (sessionId: string) => Awaitable<string | null>;
  sessionDiscordUrl: (sessionId: string) => Promise<string | null>;
  instructions: { service: InstructionService; subscribe: (listener: InstructionEventListener) => () => void };
  postToControlChannel: (text: string) => Promise<boolean>;
  /** 人間依頼マーカーの解釈 (src/discord/human-command-marker.ts、core.ts から渡す)。 */
  parseHumanCommands: HumanCommandParser;
  boardRows: () => Promise<ControlBoardRowWithLink[]>;
  sessions: Pick<SessionsRepo, "findSession" | "findAllActive">;
  taskStore: Pick<TaskStore, "read" | "readReference">;
  deskRouting: DeskRoutingRuntimeDeps;
  sprints: SprintDialoguesRepository;
  /** 巡回の先頭で期限切れの起動提案 (pending → expired) を更新する任意フック。 */
  expirePendingProposals?: () => Promise<number>;
  log: { info(message: string): void; warn(message: string): void };
}

export interface V5Runtime {
  desk: DeskRuntime;
  cards: ControlCardsRuntime;
  deskApi: DeskApiDeps;
  cardsApi: ControlCardsApiDeps;
  deskDiscord: DeskDiscordPort;
  sessionProgress: () => Promise<SessionWithProgress[]>;
  /** 動いているセッションの dots への定期報告 (control-session.md §14)。core.ts が start / stop する。 */
  sessionReport: DotsReportDispatch;
  humanRequestDone: (input: { sessionMessageId: number; index: number; userId: string }) => void;
}

export function createV5Runtime(deps: V5Deps): V5Runtime {
  const webUrl = (path: string) => `${deps.webBase.replace(/\/+$/, "")}${path}`;
  const desk = createDeskRuntime({
    db: deps.dbPort,
    concordiaUrl: deps.concordiaUrl,
    isEnabled: deps.flags.deskEnabled,
    isCostBlocked: deps.isCostBlocked,
    workspaceRoot: deps.workspaceRoot,
    departmentId: async () => {
      const id = deps.flags.deskDepartmentId();
      return id && await deps.departmentExists(id) ? id : null;
    },
    writePrompt: deps.writePrompt,
    routing: deps.deskRouting,
  });
  const cards = createControlCardsRuntime({
    db: deps.dbPort,
    isEnabled: deps.flags.controlEnabled,
    isDotsTriageEnabled: deps.flags.dotsTriageEnabled,
    settings: deps.settings,
    projectOf: deps.projectOf,
    webUrl,
    instructions: {
      register: async (input) => deps.instructions.service.register(input),
      status: async (id) => (await deps.instructions.service.get(id))?.status ?? null,
      subscribe: deps.instructions.subscribe,
    },
    postToControlChannel: deps.postToControlChannel,
    parseHumanCommands: deps.parseHumanCommands,
    deskIssues: () => desk.service.repo.routingIssues(),
    activeSessions: () => deps.sessions.findAllActive(),
    ...(deps.expirePendingProposals ? { expirePendingProposals: deps.expirePendingProposals } : {}),
    log: deps.log,
  });
  const sessionLinks = async (sessionId: string) => ({ discord: await deps.sessionDiscordUrl(sessionId), web: webUrl(`/sessions/${sessionId}`) });
  const cardSummary = (card: ControlCard) => ({
    id: card.id, card_kind: card.card_kind, summary: card.summary, state: card.state, priority: card.priority,
    raised_at: card.raised_at, closed_at: card.closed_at,
  });
  const progress = createSessionProgressReader({
    db: deps.dbPort,
    boardRows: deps.boardRows,
    hasTaskLinks: (metadata) => readSessionTaskLinks(metadata).length > 0,
    readTaskLinks: async (sessionId) => {
      const result = await readLinkedTaskViews({ sessions: deps.sessions, tasks: deps.taskStore, sessionId });
      if (result.kind !== "current") return null;
      return result.links.map((link) => ({ reference: link.task_reference, status: link.status, state: link.state }));
    },
  });
  const sessionProgress = async (): Promise<SessionWithProgress[]> => Promise.all((await progress.read()).map(async (row) => {
    const request = await desk.service.findBySession(row.session_id);
    return { ...row, desk_request_id: request?.id ?? null,
      desk_task_reference: request?.task_reference ?? null,
      gen5_stage: request ? (await desk.service.repo.gen5Stage(row.session_id))?.label ?? null : null };
  }));
  const sessionReport = createDotsReportDispatch({
    isEnabled: () => deps.flags.controlEnabled() && deps.flags.dotsSessionReportEnabled(),
    intervalMinutes: deps.flags.dotsSessionReportIntervalMinutes,
    sessions: sessionProgress,
    providers: async () => new Map((await deps.sessions.findAllActive()).map((session) => [session.id, session.provider])),
    state: deps.settings,
    registerOnce: (input) => deps.instructions.service.registerOnce(input),
    listUnreceivedBefore: (prefix, cutoff) => deps.instructions.service.listUnreceivedBefore(prefix, cutoff),
    closeUnreceived: (id, summary, detail) => deps.instructions.service.closeUnreceived(id, summary, detail),
    now: Date.now,
    log: deps.log,
  });
  return {
    desk,
    cards,
    deskApi: {
      service: desk.service, sessionLinks,
      cardsForSession: async (id) => (await cards.service.bySession(id)).map(cardSummary),
      cardsForRequest: async (id) => (await cards.service.byDeskRequest(id)).map(cardSummary),
    },
    cardsApi: { service: cards.service, sprints: async () => deps.sprints.list() },
    deskDiscord: {
      submit: (input, tx) => desk.service.submit(input, tx),
      attachThread: (id, threadId) => desk.service.attachThread(id, threadId),
      get: (id) => desk.service.get(id),
      findBySession: (sessionId) => desk.service.findBySession(sessionId),
      attachRequestListener: (listener) => desk.attachListener(listener),
      attachCardListener: (listener) => cards.attachListener(listener),
      attachReminder: (deliver) => cards.attachDeskReminder(deliver),
      sessionLinks,
      webUrl,
    },
    sessionProgress,
    sessionReport,
    humanRequestDone: ({ sessionMessageId, index, userId }) => {
      void cards.service.markHumanCommandDone(sessionMessageId, index, `discord:${userId}`)
        .catch((error) => deps.log.warn(`human-command card close failed: ${String(error)}`));
    },
  };
}
