/**
 * API で動かす相談の部品をつなぐ (composition)。 register-core から 1 度だけ呼ぶ。
 *
 * - キーは separate-account-key.ts (起動時に env から外して封じたもの) からだけ読む。
 * - frame は Cc 自身の transcript-frame の受け口へ渡す (情報保護の判定・保存・中継を Lictor の frame と同じ道で通す)。
 * - 費用は組織キー予算 (consult-api-budget.ts) で呼び出しごとに予約・精算する。 予算の口が無ければ答えない。
 * - 止めた依頼者は、 管理者の一覧 (consult_requester_blocks) を見る。
 * - 設定 (履歴の長さ・Web 取得のドメイン) は consult-api-config.ts が env から読む。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION)
 */
import { tmpdir } from "node:os";
import type { SessionsRepo } from "../../db/sessions-repo.js";
import type { TranscriptLogsRepo } from "../../db/transcript-logs-repo.js";
import type { ConsultationSafetyService } from "../safety-service.js";
import type { ConsultRequesterBlocksRepo } from "../../db/consult-intake-repo.js";
import { consultHistoryMaxTokensFromEnv, consultWebFetchAllowedDomainsFromEnv } from "./consult-api-config.js";
import { separateAccountAnthropicKey, separateAccountOpenAiKey } from "../../rules/separate-account-key.js";
import { consultAttachmentDir, requesterFromSessionMetadata } from "../consult-attachments.js";
import { consultFetchLinkScript } from "../consult-fetch-link.js";
import { loadInlineRoleGuidance } from "../role-guidance-files.js";
import { createAnthropicConsultClient } from "./anthropic-consult-client.js";
import { createOpenAiConsultClient } from "./openai-consult-client.js";
import { CONSULT_ATTACHMENT_TOTAL_MAX_BYTES, readConsultAttachments } from "./consult-api-attachments.js";
import { createConsultFetchLinkTool, CONSULT_FETCH_TOOL_AUDIT_NAME } from "./consult-fetch-link-tool.js";
import { buildConsultApiSystemPrompt, consultApiRestriction } from "./consult-api-prompt.js";
import { ConsultApiRunner, type ConsultTranscriptFrame, type ConsultTurnBudgetPort } from "./consult-api-runner.js";
import { readConsultApiMetadata } from "./consult-api-session.js";
import type { ConsultCcTool } from "./consult-api-types.js";

const TRANSCRIPT_PAGE = 1000;
const RELAY_WAIT_MS = 30_000;
const RELAY_POLL_MS = 500;

export interface ConsultApiRuntimeDeps {
  repo: Pick<SessionsRepo, "findSession">;
  transcriptLogs: Pick<TranscriptLogsRepo, "listBySession">;
  channelDirectory: { findSessionChannel(sessionId: string): Promise<{ status: string } | null> };
  /** 相談の情報保護の判定 (相談 API は判定が無ければ起動しない)。 */
  consultationSafety: ConsultationSafetyService;
  /** 組織キー予算の口。 無ければ答えない (fail-closed)。 */
  budget: ConsultTurnBudgetPort | null;
  /** 管理者が止めた依頼者。 */
  blocks: () => Pick<ConsultRequesterBlocksRepo, "has"> | null;
  /** transcript を残す日数。 */
  transcriptRetentionDays: number;
  env?: Readonly<Record<string, string | undefined>>;
  /** 相談用ディレクトリの置き場所 (取得器のスクリプトの場所を決める)。 */
  consultWorkspaceRoot: string | undefined;
  /** 本社の相談だけに添える社内資料の地図。 */
  knowledgeContext?: () => Promise<string | null>;
  postFrame(sessionId: string, seq: number, frame: ConsultTranscriptFrame): Promise<void>;
  log: { info(message: string): void; warn(message: string): void };
  guidanceLog: { warn(details: unknown, message: string): void };
  /** API を呼ぶ fetch (テストで差し替える。 既定は globalThis.fetch)。 */
  fetcher?: typeof fetch;
  /** 相談部屋への結び付けを待つ上限 (ミリ秒)。 */
  relayWaitMs?: number;
}

async function readTranscript(repo: Pick<TranscriptLogsRepo, "listBySession">, sessionId: string) {
  const entries: { id: number; seq: number; kind: string; payload: unknown }[] = [];
  let since: number | undefined;
  for (;;) {
    const page = await repo.listBySession(sessionId, { ...(since !== undefined ? { since_id: since } : {}), limit: TRANSCRIPT_PAGE });
    entries.push(...page);
    if (page.length < TRANSCRIPT_PAGE) return entries;
    since = page[page.length - 1]!.id;
  }
}

export function createConsultApiRuntime(deps: ConsultApiRuntimeDeps): ConsultApiRunner {
  const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));
  const env = () => deps.env ?? process.env;
  const safety = deps.consultationSafety;
  return new ConsultApiRunner({
    findSession: async (id) => await deps.repo.findSession(id) ?? null,
    transcript: async (sessionId) => await readTranscript(deps.transcriptLogs, sessionId),
    nextSeq: async (sessionId) => {
      const last = (await deps.transcriptLogs.listBySession(sessionId, { tail: true, limit: 1 }))[0];
      return last ? last.seq + 1 : 0;
    },
    postFrame: deps.postFrame,
    apiKey: (vendor) => (vendor === "anthropic" ? separateAccountAnthropicKey() : separateAccountOpenAiKey()),
    createClient: (meta, apiKey) => meta.vendor === "anthropic"
      ? createAnthropicConsultClient({ apiKey, model: meta.model, effort: meta.effort, ...(deps.fetcher ? { fetcher: deps.fetcher } : {}) })
      : createOpenAiConsultClient({ apiKey, model: meta.model, effort: meta.effort, ...(deps.fetcher ? { fetcher: deps.fetcher } : {}) }),
    tools: async (session) => {
      if (!deps.consultWorkspaceRoot) return [];
      const tool = await createConsultFetchLinkTool({
        script: consultFetchLinkScript(deps.consultWorkspaceRoot),
        gate: async (url) => {
          if ((await deps.repo.findSession(session.id))?.status !== "active") return false;
          const verdict = await safety.check({ sessionId: session.id, phase: "tool", tool: CONSULT_FETCH_TOOL_AUDIT_NAME, text: url });
          return !verdict.blocked;
        },
      });
      return tool ? [tool] : [];
    },
    serverTools: (meta) => ({
      // Web 取得は本社の Anthropic の相談だけ (子会社・組織外の相談では渡さない)。
      webFetch: meta.vendor === "anthropic" && meta.scope === "head-office",
      webFetchAllowedDomains: consultWebFetchAllowedDomainsFromEnv(env()),
    }),
    systemPrompt: async (session, tools: readonly ConsultCcTool[], serverTools) => buildConsultApiSystemPrompt({
      restriction: consultApiRestriction({ fetchLink: tools.some((tool) => tool.name === "fetch_link"), webFetch: serverTools.webFetch }),
      // 役職フォルダ (セッションの作業フォルダ) の AGENTS.md・スキルを Cc が読んで載せる。
      roleGuidance: await loadInlineRoleGuidance(session.repo_path, "api", deps.guidanceLog),
      // 社内資料の地図は本社の相談だけ (子会社には渡さない)。
      knowledgeContext: readConsultApiMetadata(session.metadata)?.scope !== "head-office" ? null : await (async () => {
        try { return (await deps.knowledgeContext?.()) ?? null; } catch { return null; }
      })(),
    }),
    readAttachments: (session, text, budget) => readConsultAttachments(
      text,
      consultAttachmentDir(tmpdir(), requesterFromSessionMetadata(session.metadata)),
      budget,
    ),
    attachmentBudgetBytes: CONSULT_ATTACHMENT_TOTAL_MAX_BYTES,
    requesterBlocked: async (platform, requesterId) => (await deps.blocks()?.has(platform, requesterId)) ?? false,
    budget: deps.budget,
    historyMaxTokens: () => consultHistoryMaxTokensFromEnv(env()),
    historyRetentionSec: deps.transcriptRetentionDays * 86_400,
    waitForRelayTarget: async (sessionId) => {
      for (let waited = 0; waited < (deps.relayWaitMs ?? RELAY_WAIT_MS); waited += RELAY_POLL_MS) {
        if ((await deps.channelDirectory.findSessionChannel(sessionId))?.status === "active") return;
        if ((await deps.repo.findSession(sessionId))?.status !== "active") return;
        await sleep(RELAY_POLL_MS);
      }
    },
    promptBlocked: async (sessionId: string, text: string) => (await safety.check({ sessionId, phase: "prompt", text })).blocked,
    log: deps.log,
  });
}

