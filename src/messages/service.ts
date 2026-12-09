/**
 * eventBus 購読 → projector (`project.ts`) → repo 永続化 → `session.message` /
 * `session.message.summary` emit (spec/feature/session-message-layer.md §4)。
 */

import { eventBus, eventSessionId, type ConcordiaEvent, type SessionMessagePayload } from "../events.js";
import type { SessionMessagesRepo, SessionMessageRow } from "../db/session-messages-repo.js";
import { projectEvent, ToolUseDedupeContext, type ProjectContext, type ProjectedMessage } from "./project.js";
import { InjectEchoLedger } from "./inject-echo.js";
import { projectTurnStatus } from "./turn-status.js";
import type { Awaitable } from "../shared/awaitable.js";
import { createChildLogger } from "../shared/logger.js";

const log = createChildLogger("session-messages");

/** ProjectContext 起動時復元 (tool-use dedupe_key) で遡る最大件数。 project.ts の LRU 上限と揃える。 */
const TOOL_USE_CONTEXT_RESTORE_LIMIT = 200;

export interface SessionMessageServiceDeps {
  repo: SessionMessagesRepo;
  /**
   * assistant の thinking frame を session_messages に落とすか (既定 OFF —
   * 2026-08-12 neco 指示: 中継面に thinking が出るのは不要なことが多い)。
   * 未注入時も OFF。値は都度解決 (WebUI から再起動なしで切替可)。
   * セッションごとに部署の出力方針で上書きできる (spec/feature/departments.md §9.4)。
   */
  isThinkingEnabled?: (sessionId: string) => Awaitable<boolean>;
  isFinalOnly?: (sessionId: string) => Awaitable<boolean>;
  /** テスト差し替え用。 既定は eventBus.subscribe。 */
  subscribe?: (listener: (ev: ConcordiaEvent) => unknown) => () => void;
  /** テスト差し替え用。 既定は eventBus.emit。 */
  emit?: (ev: ConcordiaEvent) => void;
}

export class SessionMessageService {
  private readonly contexts = new Map<string, ProjectContext>();
  private readonly echoes = new Map<string, InjectEchoLedger>();
  /** セッションごとの投影の待ち行列。 DB の読み書きを待つ間も、 届いた順に 1 件ずつ投影する。 */
  private readonly queues = new Map<string, Promise<void>>();

  constructor(private readonly deps: SessionMessageServiceDeps) {}

  start(): () => void {
    const subscribe = this.deps.subscribe ?? ((listener: (ev: ConcordiaEvent) => unknown) => eventBus.subscribe(listener));
    // 投影の完了を返す (enqueue は reject しない)。 待つかどうかは購読側が決める。
    return subscribe((ev) => this.enqueue(ev));
  }

  /** 同じセッションの event は前の投影が終わってから投影する。 失敗は後続を止めない。 */
  enqueue(ev: ConcordiaEvent): Promise<void> {
    const key = eventSessionId(ev);
    if (!key) return Promise.resolve();
    const previous: Promise<void> = this.queues.get(key) ?? Promise.resolve();
    const next: Promise<void> = previous.then(() => this.project(ev)).catch((error: unknown) => {
      log.warn(`session message projection failed session=${key}: ${(error as Error).message}`);
    });
    this.queues.set(key, next);
    void next.then(() => { if (this.queues.get(key) === next) this.queues.delete(key); });
    return next;
  }

  async project(ev: ConcordiaEvent): Promise<void> {
    const sessionId = eventSessionId(ev);
    if (!sessionId) return;
    if ((ev.type === "transcript.frame" && ev.kind === "turn") || ev.type === "session.ended" || ev.type === "session.lost") {
      const turn = projectTurnStatus(ev, await this.deps.repo.currentTurn(sessionId), (await this.deps.isFinalOnly?.(sessionId)) === true);
      if (turn) await this.persistAndEmit(sessionId, ev.ts, turn);
    }
    // thinking は既定で記録しない (記録しなければ WebUI / Discord / Slack の全面から消える)。
    if (ev.type === "transcript.frame" && ev.kind === "thinking" && !await this.deps.isThinkingEnabled?.(sessionId)) {
      return;
    }
    const ctx = await this.contextFor(sessionId);
    for (const msg of projectEvent(ev, ctx)) {
      let ledger = this.echoes.get(sessionId);
      if (!ledger) { ledger = new InjectEchoLedger(); this.echoes.set(sessionId, ledger); }
      if (ev.type === "transcript.frame" && msg.author_type === "user" && msg.op === "create") {
        const priorId = msg.dedupe_key ? await this.deps.repo.findIdByDedupeKey(sessionId, msg.dedupe_key) : null;
        const prior = priorId ? await this.deps.repo.getById(priorId) : null;
        const echo = prior?.metadata?.echo_identity_verified === true
          ? prior.metadata.echo_of_message_id : ledger.consume(msg.content, ev.ts);
        if (typeof echo === "number") msg.metadata = { ...msg.metadata, echo_of_message_id: echo };
      }
      const row = await this.persistAndEmit(sessionId, ev.ts, msg);
      if (ev.type === "session.inject") ledger.remember(row.id, row.content, ev.ts);
    }
    if (ev.type === "session.ended" || ev.type === "session.lost") this.echoes.delete(sessionId);
  }

  private async contextFor(sessionId: string): Promise<ProjectContext> {
    let ctx = this.contexts.get(sessionId);
    if (!ctx) {
      ctx = new ToolUseDedupeContext();
      await this.hydrateContext(sessionId, ctx);
      this.contexts.set(sessionId, ctx);
    }
    return ctx;
  }

  /**
   * 再起動でメモリ上の LRU が失われても、直後の tool-result frame が元の tool / Task
   * message を更新し続けられるよう、直近 tool-use の dedupe_key を repo から復元する。
   * repo は新しい順で返すため、 逆順に詰め直して LRU の新しさ順序を保つ。
   */
  private async hydrateContext(sessionId: string, ctx: ProjectContext): Promise<void> {
    const recent = await this.deps.repo.listRecentToolUseDedupeKeys(sessionId, TOOL_USE_CONTEXT_RESTORE_LIMIT);
    for (const entry of recent.slice().reverse()) {
      const toolUseId = typeof entry.metadata?.tool_use_id === "string" ? entry.metadata.tool_use_id : null;
      // 復元できるのは dedupe_key だけ。 ツール名とコマンドは永続化していないので
      // (成功分を含めた全引数を DB に残さない方針)、 再起動をまたいだ
      // tool-result の失敗内訳はエラー出力だけになる。
      if (toolUseId) ctx.rememberToolUse(toolUseId, { dedupeKey: entry.dedupe_key, tool: "", inputPreview: "" });
    }
  }

  private async persistAndEmit(sessionId: string, ts: number, msg: ProjectedMessage): Promise<SessionMessageRow> {
    const existingId = msg.op === "update" && msg.dedupe_key !== null
      ? await this.deps.repo.findIdByDedupeKey(sessionId, msg.dedupe_key)
      : null;
    const existing = existingId == null ? null : await this.deps.repo.getById(existingId);
    const referenceId = msg.reference_dedupe_key
      ? await this.deps.repo.findIdByDedupeKey(sessionId, msg.reference_dedupe_key)
      : (existing?.reference_id ?? null);
    const metadata = msg.metadata === undefined
      ? (existing?.metadata ?? null)
      : { ...(existing?.metadata ?? {}), ...msg.metadata };
    const { row, op } = await this.deps.repo.upsert({
      session_id: sessionId,
      ts,
      author_type: msg.author_type ?? existing?.author_type ?? "system",
      author_label: msg.author_label ?? existing?.author_label ?? "System",
      author_platform: msg.author_platform === undefined
        ? (existing?.author_platform ?? null)
        : msg.author_platform,
      content: msg.content ?? existing?.content ?? "",
      embeds: msg.embeds === undefined ? (existing?.embeds ?? null) : msg.embeds,
      components: msg.components === undefined ? (existing?.components ?? null) : msg.components,
      attachments: msg.attachments === undefined ? (existing?.attachments ?? null) : msg.attachments,
      reference_id: referenceId,
      metadata,
      dedupe_key: msg.dedupe_key,
    });

    const emit = this.deps.emit ?? ((e: ConcordiaEvent) => eventBus.emit(e));
    const emittedTs = row.edited_ts ?? row.ts;
    emit({
      type: "session.message",
      target_session_id: sessionId,
      op,
      message: toPayload(row),
      ts: emittedTs,
    });
    emit({
      type: "session.message.summary",
      target_session_id: sessionId,
      latest_id: row.id,
      ts: emittedTs,
    });
    return row;
  }
}

function toPayload(row: SessionMessageRow): SessionMessagePayload {
  return {
    id: row.id,
    session_id: row.session_id,
    ts: row.ts,
    edited_ts: row.edited_ts,
    author_type: row.author_type,
    author_label: row.author_label,
    author_platform: row.author_platform,
    content: row.content,
    embeds: row.embeds,
    components: row.components,
    attachments: row.attachments,
    reference_id: row.reference_id,
    metadata: row.metadata,
    dedupe_key: row.dedupe_key,
  };
}
