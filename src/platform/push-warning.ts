import type { Awaitable } from "../shared/awaitable.js";
/** @implements spec/feature/danger-command-approval.md — transport-neutral contract */
export interface PushWarning {
  remoteName: "origin";
  remoteUrl: string;
  updates: Array<{ localRef: string; localSha: string; remoteRef: string; remoteSha: string }>;
}
export interface PushWarningPrompt {
  sessionId: string;
  repoPath: string;
  branch: string;
  push: PushWarning;
}
export type PushWarningDecision = "approved" | "denied" | "unavailable" | "busy";
export interface PushWarningChannel {
  owns(sessionId: string): Awaitable<boolean>;
  request(prompt: PushWarningPrompt): Promise<PushWarningDecision>;
}
export interface PushWarningBridge {
  register(channel: PushWarningChannel): () => void;
  format(prompt: PushWarningPrompt): string;
  requester(sessionId: string): Awaitable<{ platform: "discord" | "slack"; userId: string } | null>;
}
