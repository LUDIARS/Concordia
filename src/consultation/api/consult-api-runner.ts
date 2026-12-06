/**
 * API で動かす相談の進行 (application)。 相談者の発言が来るたびに、 Cc が持つ履歴で API を 1 ターン呼び、 回答を返す。
 *
 * - 受け取るのは、 そのセッションの依頼者 (起動のときに受付の控えで確かめた人) の発言だけ。 ほかの人の発言・Cc の自動の注入
 *   (作業ポリシー・終了の指示・停滞の催促など) は API の相談には渡さない。
 * - 発言は transcript に相談者の発言 (role=user) として残し、 履歴は毎ターン transcript から組み立てる
 *   (consult-api-history.ts)。 履歴は推定トークン数の上限まで古い方から落とす。 添付は最新の発言のものだけを添える。
 * - 毎ターン、 止めた依頼者でないこと・依頼者ごと (1 日) とセッションごとの回数・費用の上限を確かめる。 超えたら API を呼ばない。
 * - 回答はキーの伏せ字 (redactSecrets) を通してから、 transcript-frame の受け口 (相談の情報保護の判定・保存・
 *   Discord への中継) へ最終回答 (phase=final_answer) として渡す。
 * - 相談者の発言は API へ渡す前に相談の情報保護の判定 (phase prompt) を通す。 止めた発言は transcript にも履歴にも本文を残さない。
 * - 相談者には定型文だけを見せる。 env の名前・エラーの詳細はログにだけ出す。
 * - 履歴の保存期間 (transcript_logs) を過ぎて古い発言が消えたセッションでは、 その旨を回答に一度添える。
 * - 1 ターンごとに費用台帳へ記録する (依頼者は ID のハッシュだけ)。
 * - 同じセッションの発言は順に処理する。 セッションが終われば呼び出しを止める。
 * - キーが無いときは呼ばない。 個人のログインへは落とさない。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §6・§8
 */
import { parseInjectSource } from "../../shared/inject-source.js";
import type { ConcordiaEvent } from "../../events.js";
import type { CostOneShotInput } from "../../db/cost-one-shot-calls-repo.js";
import type { SessionRow } from "../../shared/types.js";
import { redactSecrets } from "../../rules/separate-account-auth.js";
import type { OpenAiConsultPrice } from "./consult-api-config.js";
import { consultApiCostEntry, consultRequesterHash } from "./consult-api-cost.js";
import { consultHistoryFromTranscript, type TranscriptEntryView } from "./consult-api-history.js";
import {
  consultTurnAllowed,
  startOfUtcDayMs,
  trimConsultHistory,
  type ConsultApiLimits,
  type ConsultLimitVerdict,
  type ConsultUsageWindow,
} from "./consult-api-limits.js";
import { requesterKey } from "./consult-api-requester.js";
import { CONSULT_API_PROVIDER, readConsultApiMetadata, type ConsultApiSessionMetadata } from "./consult-api-session.js";
import type {
  ConsultAttachmentPart,
  ConsultCcTool,
  ConsultModelClient,
  ConsultServerTools,
  ConsultTurn,
  ConsultTurnOutcome,
} from "./consult-api-types.js";

export interface ConsultTranscriptFrame {
  kind: "text";
  payload: { role: "user" | "assistant"; text: string; phase?: "final_answer"; source?: string };
}

export interface ConsultApiRunnerPorts {
  findSession(id: string): SessionRow | null;
  /** そのセッションの transcript (古い順、 全件)。 */
  transcript(sessionId: string): TranscriptEntryView[];
  /** 次に使う transcript の seq。 */
  nextSeq(sessionId: string): number;
  /** transcript-frame の受け口へ渡す (情報保護の判定・保存・中継はそちらが行う)。 */
  postFrame(sessionId: string, seq: number, frame: ConsultTranscriptFrame): Promise<void>;
  /** 組織名義のキー (vendor ごと。 未設定なら null)。 */
  apiKey(vendor: ConsultApiSessionMetadata["vendor"]): string | null;
  createClient(meta: ConsultApiSessionMetadata, apiKey: string): ConsultModelClient;
  /** Cc 側の道具 (fetch_link)。 */
  tools(session: SessionRow): Promise<ConsultCcTool[]>;
  /** サーバー側の道具の設定 (Web 取得を渡すか・許すドメイン)。 */
  serverTools(meta: ConsultApiSessionMetadata): ConsultServerTools;
  systemPrompt(session: SessionRow, tools: readonly ConsultCcTool[], serverTools: ConsultServerTools): Promise<string>;
  /** 添付を読み込む (発言の本文に書かれた、 相談者の添付の置き場所の中のファイルだけ)。 */
  readAttachments(session: SessionRow, text: string, budget: { remaining: number }): Promise<ConsultAttachmentPart[]>;
  attachmentBudgetBytes: number;
  recordCost(entry: CostOneShotInput): void;
  /** 依頼者の相談を止めているか (管理者の一覧・env)。 */
  requesterBlocked(platform: "discord" | "slack", requesterId: string): boolean;
  /** 上限 (呼ぶたびに読む)。 */
  limits(): ConsultApiLimits;
  /** 費用台帳から、 指定時刻以降の相談 API の回数・費用 (requester は consultRequesterHash の値)。 */
  usageSince(input: { sinceMs: number; requester?: string; sessionId?: string }): ConsultUsageWindow;
  /** OpenAI の単価 (未設定なら null = 計上できない)。 */
  openAiPrice(): OpenAiConsultPrice | null;
  /** transcript を残す秒数 (これより古いセッションは履歴が欠けている)。 */
  historyRetentionSec: number;
  /**
   * 相談部屋 (Discord) への結び付けを待つ。 結び付く前の frame は中継されないので、 初回のターンはこれを待ってから始める。
   * 待ちきれなくても始める (結び付かない起動もある)。
   */
  waitForRelayTarget(sessionId: string): Promise<void>;
  /** 相談者の発言を情報保護の判定に通す (true = 止める)。 相談 API は判定が無ければ起動しない (register-core)。 */
  promptBlocked(sessionId: string, text: string): Promise<boolean>;
  log: { info(message: string): void; warn(message: string): void };
  nowMs?: () => number;
}

/** 相談者に見せる定型文 (キー・env の名前・応答本文・内部のパス・エラーの詳細を含めない)。 */
export const CONSULT_API_TEXT = {
  refusal: "この内容にはお答えできません。表現を変えるか、別の聞き方でもう一度お試しください。",
  blockedPrompt: "相談の情報保護のため、この発言は AI に渡していません。個人情報や社外秘の内容を含めずに、もう一度送ってください。",
  error: "回答を作れませんでした。少し時間をおいてもう一度送ってください。続く場合は管理者に連絡してください。",
  unavailable: "いまは相談を受け付けられません。管理者に連絡してください。",
  blockedRequester: "この相談はお受けできません。",
  dailyLimit: "今日の相談の上限に達しました。明日もう一度お試しください。",
  sessionLimit: "この相談の上限に達しました。続ける場合は、新しい相談として始めてください。",
  uncountable: "いまは相談を受け付けられません (費用を確かめられません)。管理者に連絡してください。",
  historyExpired: "(古いやりとりは保存期間を過ぎて消えたため、最近のやりとりだけをもとに答えています。必要なら前提をもう一度書いてください。)",
} as const;
/** 情報保護の判定で止めた発言の代わりに transcript に残す文。 */
export const CONSULT_API_BLOCKED_PROMPT_PLACEHOLDER = "(相談の情報保護の判定で止めた発言)";

/** 上限の判定の結果を相談者への定型文にする (純関数)。 */
export function consultLimitText(verdict: Exclude<ConsultLimitVerdict, { ok: true }>): string {
  if (verdict.reason === "uncountable") return CONSULT_API_TEXT.uncountable;
  return verdict.reason.startsWith("daily") ? CONSULT_API_TEXT.dailyLimit : CONSULT_API_TEXT.sessionLimit;
}

/** API の相談のセッションか。 */
export function isConsultApiSession(session: Pick<SessionRow, "provider"> | null | undefined): boolean {
  return session?.provider === CONSULT_API_PROVIDER;
}

/** 注入がそのセッションの依頼者の発言か (純関数)。 依頼者の分からないセッションは誰の発言も通さない。 */
export function isConsultRequesterSource(source: string | null | undefined, meta: ConsultApiSessionMetadata | null): boolean {
  const parsed = parseInjectSource(source);
  if (!parsed.platform || !parsed.userId || !meta?.requester) return false;
  return parsed.platform === meta.requester.platform && parsed.userId === meta.requester.id;
}

export class ConsultApiRunner {
  private readonly queues = new Map<string, Promise<void>>();
  private readonly aborts = new Map<string, AbortController>();

  constructor(private readonly ports: ConsultApiRunnerPorts) {}

  /** 起動直後の初回指示でターンを始める。 */
  start(sessionId: string, initialText: string): Promise<void> {
    // 待つ間に届いた相談者の発言は、 初回のターンの後に回す (同じ列に並べる)。
    return this.enqueue(sessionId, initialText, undefined,
      () => this.ports.waitForRelayTarget(sessionId).catch(() => {}));
  }

  /** eventBus の購読口。 */
  handleEvent(event: ConcordiaEvent): void {
    if (event.type === "session.inject") {
      const session = this.ports.findSession(event.target_session_id);
      if (!isConsultApiSession(session) || session?.status !== "active") return;
      if (!isConsultRequesterSource(event.source, readConsultApiMetadata(session.metadata))) return;
      void this.enqueue(event.target_session_id, event.text, event.source ?? undefined);
      return;
    }
    if (event.type === "session.ended" || event.type === "session.lost") {
      this.aborts.get(event.session_id)?.abort();
    }
  }

  /** 処理中・待ち中のターンが終わるまで待つ (テスト用)。 */
  async idle(sessionId: string): Promise<void> {
    await this.queues.get(sessionId);
  }

  private enqueue(sessionId: string, text: string, source: string | undefined, before?: () => Promise<void>): Promise<void> {
    const previous = this.queues.get(sessionId) ?? Promise.resolve();
    const next = previous.then(async () => {
      await before?.();
      await this.runTurn(sessionId, text, source);
    }).catch((error: unknown) => {
      this.ports.log.warn(`consult-api turn failed session=${sessionId}: ${(error as Error).message}`);
    });
    this.queues.set(sessionId, next);
    void next.finally(() => {
      if (this.queues.get(sessionId) === next) this.queues.delete(sessionId);
    });
    return next;
  }

  private async post(sessionId: string, frame: ConsultTranscriptFrame): Promise<void> {
    await this.ports.postFrame(sessionId, this.ports.nextSeq(sessionId), frame);
  }

  private async answer(sessionId: string, text: string): Promise<void> {
    await this.post(sessionId, { kind: "text", payload: { role: "assistant", text, phase: "final_answer" } });
  }

  /** 履歴を組み立てる。 上限まで古い方から落とし、 添付は最新の相談者の発言のものだけを読む。 */
  private async buildTurns(session: SessionRow, entries: readonly TranscriptEntryView[]): Promise<{ turns: ConsultTurn[]; dropped: number }> {
    const trimmed = trimConsultHistory(consultHistoryFromTranscript(entries), this.ports.limits().historyMaxTokens);
    const turns = trimmed.turns;
    const last = turns.length - 1;
    if (last >= 0 && turns[last]!.role === "user") {
      const budget = { remaining: this.ports.attachmentBudgetBytes };
      turns[last] = { ...turns[last]!, attachments: await this.ports.readAttachments(session, turns[last]!.text, budget) };
    }
    return { turns, dropped: trimmed.dropped };
  }

  /** 保存期間を過ぎて古い発言が消えたセッションで、 まだ知らせていなければ true。 */
  private historyExpiredNotice(session: SessionRow, entries: readonly TranscriptEntryView[], nowMs: number): boolean {
    if (session.started_at > Math.floor(nowMs / 1000) - this.ports.historyRetentionSec) return false;
    return !entries.some((entry) => {
      const payload = entry.payload as { text?: unknown } | null;
      return typeof payload?.text === "string" && payload.text.includes(CONSULT_API_TEXT.historyExpired);
    });
  }

  private async runTurn(sessionId: string, text: string, source: string | undefined): Promise<void> {
    const session = this.ports.findSession(sessionId);
    if (!isConsultApiSession(session) || session!.status !== "active") return;
    const meta = readConsultApiMetadata(session!.metadata);
    const sourceField = source ? { source } : {};
    if (!meta) {
      this.ports.log.warn(`consult-api metadata is missing session=${sessionId}`);
      await this.post(sessionId, { kind: "text", payload: { role: "user", text, ...sourceField } });
      await this.answer(sessionId, CONSULT_API_TEXT.error);
      return;
    }
    if (meta.requester && this.ports.requesterBlocked(meta.requester.platform, meta.requester.id)) {
      this.ports.log.warn(`consult-api requester is blocked; session=${sessionId} was not answered`);
      await this.answer(sessionId, CONSULT_API_TEXT.blockedRequester);
      return;
    }
    // 初回指示 (source 無し) は起動の受け口で判定済み。 続きの発言だけをここで判定する。
    if (source && await this.ports.promptBlocked(sessionId, text).catch(() => true)) {
      await this.post(sessionId, { kind: "text", payload: { role: "user", text: CONSULT_API_BLOCKED_PROMPT_PLACEHOLDER, ...sourceField } });
      await this.answer(sessionId, CONSULT_API_TEXT.blockedPrompt);
      return;
    }
    await this.post(sessionId, { kind: "text", payload: { role: "user", text, ...sourceField } });
    const apiKey = this.ports.apiKey(meta.vendor);
    if (!apiKey) {
      this.ports.log.warn(`consult-api ${meta.vendor} organization key is not configured; session=${sessionId} was not answered`);
      await this.answer(sessionId, CONSULT_API_TEXT.unavailable);
      return;
    }
    const nowMs = this.ports.nowMs ?? Date.now;
    const requester = meta.requester ? consultRequesterHash(requesterKey(meta.requester.platform, meta.requester.id)) : null;
    const verdict = consultTurnAllowed({
      limits: this.ports.limits(),
      daily: requester
        ? this.ports.usageSince({ sinceMs: startOfUtcDayMs(nowMs()), requester })
        : { turns: 0, usd: 0, unpriced: 0 },
      session: this.ports.usageSince({ sinceMs: 0, sessionId }),
    });
    if (!verdict.ok) {
      this.ports.log.warn(`consult-api limit reached session=${sessionId} reason=${verdict.reason}`);
      await this.answer(sessionId, consultLimitText(verdict));
      return;
    }
    const abort = new AbortController();
    this.aborts.set(sessionId, abort);
    const startedMs = nowMs();
    let outcome: ConsultTurnOutcome;
    let expiredNotice = false;
    try {
      const entries = this.ports.transcript(sessionId);
      expiredNotice = this.historyExpiredNotice(session!, entries, startedMs);
      const tools = await this.ports.tools(session!);
      const serverTools = this.ports.serverTools(meta);
      const system = await this.ports.systemPrompt(session!, tools, serverTools);
      const { turns, dropped } = await this.buildTurns(session!, entries);
      if (dropped > 0) this.ports.log.info(`consult-api history trimmed session=${sessionId} dropped=${dropped}`);
      outcome = await this.ports.createClient(meta, apiKey).runTurn({ system, turns, tools, serverTools, signal: abort.signal });
    } finally {
      if (this.aborts.get(sessionId) === abort) this.aborts.delete(sessionId);
    }
    this.ports.recordCost(consultApiCostEntry({
      sessionId,
      vendor: meta.vendor,
      outcome,
      startedAtMs: startedMs,
      durationMs: nowMs() - startedMs,
      cwd: session!.repo_path,
      requester,
      openAiPrice: this.ports.openAiPrice(),
    }));
    if (abort.signal.aborted) return;
    if (outcome.kind === "answer") {
      const body = redactSecrets(outcome.text, [apiKey]);
      await this.answer(sessionId, expiredNotice ? `${CONSULT_API_TEXT.historyExpired}\n\n${body}` : body);
    } else if (outcome.kind === "refusal") {
      await this.answer(sessionId, CONSULT_API_TEXT.refusal);
    } else {
      this.ports.log.warn(`consult-api turn error session=${sessionId} vendor=${meta.vendor} detail=${outcome.detail}`);
      await this.answer(sessionId, CONSULT_API_TEXT.error);
    }
  }
}
