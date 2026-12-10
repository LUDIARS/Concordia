/**
 * API で動かす相談の進行 (application)。 相談者の発言が来るたびに、 Cc が持つ履歴で API を 1 ターン呼び、 回答を返す。
 *
 * - 受け取るのは、 そのセッションの依頼者 (起動のときに受付の控えで確かめた人) の発言だけ。 ほかの人の発言・Cc の自動の注入
 *   (作業ポリシー・終了の指示・停滞の催促など) は API の相談には渡さない。
 * - 発言は transcript に相談者の発言 (role=user) として残し、 履歴は毎ターン transcript から組み立てる
 *   (consult-api-history.ts)。 履歴は推定トークン数の上限まで古い方から落とす。 添付は最新の発言のものだけを添える。
 * - 最初のターンの前に、 相談の始めの通知 (AI が作ること・確かめること・事業者へ送ること・範囲・18 歳未満) を 1 度だけ出す
 *   (spec org-key-budget §8.2)。 出せなければそのターンは答えない。
 * - 毎ターン、 組織キー予算の口 (budget) で依頼者の行を引き直し、 止めた依頼者でないことを確かめる。 API の呼び出しは
 *   client が呼ぶたびに予約・精算する (meter)。 予約が通らなければ API を呼ばず、 決まった文だけを返す (金額を出さない)。
 *   予算の口が無い・依頼者の分からないセッションは答えない (fail-closed)。
 * - 回答はキーの伏せ字 (redactSecrets) を通してから、 transcript-frame の受け口 (相談の情報保護の判定・保存・
 *   Discord への中継) へ最終回答 (phase=final_answer) として渡す。
 * - 相談者の発言は API へ渡す前に相談の情報保護の判定 (phase prompt) を通す。 止めた発言は transcript にも履歴にも本文を残さない。
 * - 相談者には定型文だけを見せる。 env の名前・エラーの詳細はログにだけ出す。
 * - 履歴の保存期間 (transcript_logs) を過ぎて古い発言が消えたセッションでは、 その旨を回答に一度添える。
 * - 費用は組織キー予算の台帳 (org_budget_ledger) が正本 (呼び出しごとの精算)。 cost_one_shot_calls には書かない。
 * - 情報保護の判定で止めた発言も 1 回分として数える (F5b)。
 * - 同じセッションの発言は順に処理する。 セッションが終われば呼び出しを止める。
 * - キーが無いときは呼ばない。 個人のログインへは落とさない。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §6・§8
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.2・§8.2
 */
import { parseInjectSource } from "../../shared/inject-source.js";
import type { ConcordiaEvent } from "../../events.js";
import type { SessionRow } from "../../shared/types.js";
import { redactSecrets } from "../../rules/separate-account-auth.js";
import { orgBudgetRefusalText, type OrgBudgetRefusalReason } from "../../org-budget/budget-refusal.js";
import { consultHistoryFromTranscript, type TranscriptEntryView } from "./consult-api-history.js";
import { trimConsultHistory } from "./consult-api-limits.js";
import { consultOpeningNotice, hasOpeningNotice } from "./consult-api-notice.js";
import { CONSULT_API_PROVIDER, readConsultApiMetadata, readConsultSubsidiaryId, type ConsultApiSessionMetadata } from "./consult-api-session.js";
import type {
  ConsultAttachmentPart,
  ConsultCallMeter,
  ConsultCcTool,
  ConsultModelClient,
  ConsultServerTools,
  ConsultTurn,
  ConsultTurnOutcome,
} from "./consult-api-types.js";
import type { Awaitable } from "../../shared/awaitable.js";

export interface ConsultTranscriptFrame {
  kind: "text";
  payload: { role: "user" | "assistant"; text: string; phase?: "final_answer"; source?: string };
}

/** 1 ターン分の予算の口 (consult-api-meter.ts)。 */
export interface ConsultTurnMeter extends ConsultCallMeter {
  /** 精算していない予約を見積もり額のまま精算する (ターンの終わり)。 */
  closeOutstanding(): Promise<void>;
  /** 情報保護の判定で止めた発言を 1 回分として数える (F5b)。 */
  countBlockedTurn(): Promise<{ ok: true } | { ok: false; reason: OrgBudgetRefusalReason }>;
}

/** 組織キー予算の口 (consult-api-budget.ts の ConsultBudget)。 */
export interface ConsultTurnBudgetPort {
  openTurn(input: {
    sessionId: string;
    platform: "discord" | "slack";
    requesterId: string;
    subsidiaryId: string | null;
    vendor: ConsultApiSessionMetadata["vendor"];
    model: string;
    blocked: boolean;
  }): Promise<{ ok: true; turn: { meter: ConsultTurnMeter; endUserId: string | null } } | { ok: false; reason: OrgBudgetRefusalReason }>;
}

export interface ConsultApiRunnerPorts {
  findSession(id: string): Awaitable<SessionRow | null>;
  /** そのセッションの transcript (古い順、 全件)。 */
  transcript(sessionId: string): Awaitable<TranscriptEntryView[]>;
  /** 次に使う transcript の seq。 */
  nextSeq(sessionId: string): Awaitable<number>;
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
  /** 依頼者の相談を止めているか (管理者の一覧 consult_requester_blocks)。 */
  requesterBlocked(platform: "discord" | "slack", requesterId: string): Promise<boolean>;
  /** 組織キー予算の口。 無ければ答えない (fail-closed)。 */
  budget: ConsultTurnBudgetPort | null;
  /** 履歴の推定トークン数の上限 (呼ぶたびに読む)。 */
  historyMaxTokens(): number;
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
  historyExpired: "(古いやりとりは保存期間を過ぎて消えたため、最近のやりとりだけをもとに答えています。必要なら前提をもう一度書いてください。)",
} as const;
/** 情報保護の判定で止めた発言の代わりに transcript に残す文。 */
export const CONSULT_API_BLOCKED_PROMPT_PLACEHOLDER = "(相談の情報保護の判定で止めた発言)";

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
    // 始めの通知は最初の回答より前に出す (出せなければ初回のターンは答えない)。
    return this.enqueue(sessionId, initialText, undefined, async () => {
      await this.ports.waitForRelayTarget(sessionId).catch(() => {});
      await this.postOpeningNotice(sessionId);
    });
  }

  /** eventBus の購読口。 */
  async handleEvent(event: ConcordiaEvent): Promise<void> {
    if (event.type === "session.inject") {
      const session = await this.ports.findSession(event.target_session_id);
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

  /** 相談の始めの通知を、 まだ出していなければ出す。 */
  private async postOpeningNotice(sessionId: string): Promise<void> {
    const session = await this.ports.findSession(sessionId);
    if (!isConsultApiSession(session) || session!.status !== "active") return;
    const meta = readConsultApiMetadata(session!.metadata);
    if (!meta || hasOpeningNotice(await this.ports.transcript(sessionId))) return;
    await this.answer(sessionId, consultOpeningNotice(meta.vendor));
  }

  private async post(sessionId: string, frame: ConsultTranscriptFrame): Promise<void> {
    await this.ports.postFrame(sessionId, await this.ports.nextSeq(sessionId), frame);
  }

  private async answer(sessionId: string, text: string): Promise<void> {
    await this.post(sessionId, { kind: "text", payload: { role: "assistant", text, phase: "final_answer" } });
  }

  /** 履歴を組み立てる。 上限まで古い方から落とし、 添付は最新の相談者の発言のものだけを読む。 */
  private async buildTurns(session: SessionRow, entries: readonly TranscriptEntryView[]): Promise<{ turns: ConsultTurn[]; dropped: number }> {
    const trimmed = trimConsultHistory(consultHistoryFromTranscript(entries), this.ports.historyMaxTokens());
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
    const session = await this.ports.findSession(sessionId);
    if (!isConsultApiSession(session) || session!.status !== "active") return;
    const meta = readConsultApiMetadata(session!.metadata);
    const sourceField = source ? { source } : {};
    if (!meta) {
      this.ports.log.warn(`consult-api metadata is missing session=${sessionId}`);
      await this.post(sessionId, { kind: "text", payload: { role: "user", text, ...sourceField } });
      await this.answer(sessionId, CONSULT_API_TEXT.error);
      return;
    }
    if (!meta.requester) {
      // 依頼者の分からないセッションは予算の枠を決められないので答えない (fail-closed)。
      this.ports.log.warn(`consult-api requester is missing; session=${sessionId} was not answered`);
      await this.answer(sessionId, CONSULT_API_TEXT.unavailable);
      return;
    }
    const apiKey = this.ports.apiKey(meta.vendor);
    if (!apiKey || !this.ports.budget) {
      this.ports.log.warn(`consult-api ${apiKey ? "organization budget" : `${meta.vendor} organization key`} is not configured; session=${sessionId} was not answered`);
      await this.answer(sessionId, CONSULT_API_TEXT.unavailable);
      return;
    }
    const opened = await this.ports.budget.openTurn({
      sessionId,
      platform: meta.requester.platform,
      requesterId: meta.requester.id,
      subsidiaryId: readConsultSubsidiaryId(session!.metadata),
      vendor: meta.vendor,
      model: meta.model,
      blocked: await this.ports.requesterBlocked(meta.requester.platform, meta.requester.id),
    });
    if (!opened.ok) {
      this.ports.log.warn(`consult-api turn refused session=${sessionId} reason=${opened.reason}`);
      await this.answer(sessionId, orgBudgetRefusalText(opened.reason));
      return;
    }
    const { meter, endUserId } = opened.turn;
    // 初回指示 (source 無し) は起動の受け口で判定済み。 続きの発言だけをここで判定する。
    if (source && await this.ports.promptBlocked(sessionId, text).catch(() => true)) {
      await this.post(sessionId, { kind: "text", payload: { role: "user", text: CONSULT_API_BLOCKED_PROMPT_PLACEHOLDER, ...sourceField } });
      // 止めた発言も 1 回分として数える (F5b)。 回数が尽きていても、 相談者に見せる文は止めた理由のまま。
      const counted = await meter.countBlockedTurn();
      if (!counted.ok) this.ports.log.warn(`consult-api blocked prompt was not counted session=${sessionId} reason=${counted.reason}`);
      await this.answer(sessionId, CONSULT_API_TEXT.blockedPrompt);
      return;
    }
    await this.post(sessionId, { kind: "text", payload: { role: "user", text, ...sourceField } });
    const nowMs = this.ports.nowMs ?? Date.now;
    const abort = new AbortController();
    this.aborts.set(sessionId, abort);
    let outcome: ConsultTurnOutcome;
    let expiredNotice = false;
    try {
      const entries = await this.ports.transcript(sessionId);
      expiredNotice = this.historyExpiredNotice(session!, entries, nowMs());
      const tools = await this.ports.tools(session!);
      const serverTools = this.ports.serverTools(meta);
      const system = await this.ports.systemPrompt(session!, tools, serverTools);
      const { turns, dropped } = await this.buildTurns(session!, entries);
      if (dropped > 0) this.ports.log.info(`consult-api history trimmed session=${sessionId} dropped=${dropped}`);
      outcome = await this.ports.createClient(meta, apiKey).runTurn({ system, turns, tools, serverTools, signal: abort.signal, meter, endUserId });
    } finally {
      if (this.aborts.get(sessionId) === abort) this.aborts.delete(sessionId);
      // 例外で抜けても、 予約を残したままにしない (見積もり額で精算する)。
      await meter.closeOutstanding();
    }
    if (abort.signal.aborted) return;
    if (outcome.kind === "answer") {
      const body = redactSecrets(outcome.text, [apiKey]);
      await this.answer(sessionId, expiredNotice ? `${CONSULT_API_TEXT.historyExpired}\n\n${body}` : body);
    } else if (outcome.kind === "refusal") {
      await this.answer(sessionId, CONSULT_API_TEXT.refusal);
    } else if (outcome.kind === "budget") {
      this.ports.log.warn(`consult-api call refused by the organization budget session=${sessionId} reason=${outcome.reason}`);
      await this.answer(sessionId, orgBudgetRefusalText(outcome.reason));
    } else {
      this.ports.log.warn(`consult-api turn error session=${sessionId} vendor=${meta.vendor} detail=${outcome.detail}`);
      await this.answer(sessionId, CONSULT_API_TEXT.error);
    }
  }
}
