/**
 * Web の会話が呼ぶ口 (C++ 版だけ)。
 * 相手は 2 種類: Cc の AI (spec/feature/cc-assistant-chat.md) と、動いているセッション (spec/feature/nexus-cc-intake.md 第 9 章)。
 */
import { ccRequest } from "../../lib/cc-request.js";

export interface AssistantThread { id: string; title: string; created_at?: number | string; updated_at: number | string; busy: boolean }
export interface AssistantOverview { available: boolean; reason: string | null; threads: AssistantThread[] }
export interface AssistantMessage {
  id: string;
  role: "user" | "assistant" | "notice";
  text: string;
  created_at: number | string;
  operations?: Array<{ name: string; ok: boolean }>;
}

export interface ChatSession {
  site_id: string;
  run_id: string;
  title: string | null;
  project: string | null;
  provider: string | null;
  state: string;
  connected: boolean;
  observed_at: number | string | null;
}

export interface SessionPrompt { id: string; options: string[]; multiple: boolean; answered: boolean }
export interface LiveMessage {
  id: string;
  rev: number;
  seq: number;
  role: "user" | "assistant" | "thinking" | "tool" | "task" | "question" | "permission" | "system";
  text: string;
  created_at: number | string;
  tool?: { name: string; ok: boolean; summary?: string | null; error?: string | null } | null;
  prompt?: SessionPrompt | null;
}
export interface SessionPage {
  status: "connecting" | "live" | "unsupported" | "closed";
  closed_reason: string | null;
  state: string | null;
  cursor: string | null;
  reset: boolean;
  truncated: boolean;
  messages: LiveMessage[];
}

export type RequestResult = "pending" | "accepted" | "rejected" | "unknown";
export interface SentRequest { request_id: string; result: RequestResult; reason?: string | null }
export interface PromptAnswer { choices?: number[]; text?: string }

const ASSISTANT = "/v1/chat/assistant";
const SESSIONS = "/v1/chat/sessions";
const part = encodeURIComponent;
const threadPath = (id: string) => `${ASSISTANT}/threads/${part(id)}`;
const sessionPath = (site: string, run: string) => `${SESSIONS}/${part(site)}/${part(run)}`;
const post = <T>(path: string, body: unknown) => ccRequest<T>(path, { method: "POST", body });

export const chatApi = {
  assistant: (signal?: AbortSignal) => ccRequest<AssistantOverview>(ASSISTANT, { signal }),
  createThread: () => post<{ thread: AssistantThread }>(`${ASSISTANT}/threads`, {}),
  thread: (id: string, signal?: AbortSignal) =>
    ccRequest<{ thread: AssistantThread; messages: AssistantMessage[] }>(threadPath(id), { signal }),
  sendToAssistant: (id: string, requestId: string, text: string) =>
    post<{ request_id: string; accepted: boolean }>(`${threadPath(id)}/messages`, { request_id: requestId, text }),
  removeThread: (id: string) => ccRequest<{ ok: boolean }>(threadPath(id), { method: "DELETE" }),

  sessions: (signal?: AbortSignal) => ccRequest<{ items: ChatSession[] }>(SESSIONS, { signal }),
  session: (site: string, run: string, after: string | null, signal?: AbortSignal) =>
    ccRequest<SessionPage>(`${sessionPath(site, run)}${after === null ? "" : `?after=${part(after)}`}`, { signal }),
  sendToSession: (site: string, run: string, requestId: string, text: string) =>
    post<SentRequest>(`${sessionPath(site, run)}/messages`, { request_id: requestId, text }),
  replyToSession: (site: string, run: string, requestId: string, promptId: string, answer: PromptAnswer) =>
    post<SentRequest>(`${sessionPath(site, run)}/replies`, { request_id: requestId, prompt_id: promptId, ...answer }),
  controlSession: (site: string, run: string, requestId: string, action: "interrupt" | "end") =>
    post<SentRequest>(`${sessionPath(site, run)}/control`, { request_id: requestId, action }),
  request: (requestId: string, signal?: AbortSignal) => ccRequest<SentRequest>(`/v1/chat/requests/${part(requestId)}`, { signal }),
};
