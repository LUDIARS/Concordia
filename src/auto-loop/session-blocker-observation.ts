import type { DiscordPendingQuestionRow } from "../db/discord-repo.js";
import type { TranscriptLogEntry } from "../db/transcript-logs-repo.js";
import type { SessionEventRow } from "../shared/types.js";
import type { HumanWaitState } from "../control/human-wait.js";
import type { StallBlocker } from "./stampede-stall-policy.js";

function record(value: unknown): Record<string, unknown> {
  return value && typeof value === "object" ? value as Record<string, unknown> : {};
}

function permissionId(event: SessionEventRow): string | null {
  try {
    const id = record(JSON.parse(event.payload)).request_id;
    return typeof id === "string" ? id : null;
  } catch { return null; }
}

function outstandingCommand(frames: readonly TranscriptLogEntry[]): StallBlocker | null {
  for (let i = frames.length - 1; i >= 0; i--) {
    const frame = frames[i];
    const payload = record(frame.payload);
    // A completed turn terminates any stale tool-start frame in the tail.
    if ((frame.kind === "task" && payload.status === "complete") || frame.kind === "turn-end") break;
    if (frame.kind === "tool" && payload.type === "command_execution") {
      if (payload.status !== "inProgress" && payload.status !== "in_progress") return null;
      if (typeof payload.item_id === "string") {
        return { key: `command:${payload.item_id}`, reason: "コマンド実行", since: frame.ts * 1000 };
      }
    }
    if (frame.kind === "tool-result") return null;
    if (frame.kind === "tool-use" && ["Bash", "exec_command", "shell_command"].includes(String(payload.name))
      && typeof payload.tool_use_id === "string" && payload.tool_use_id) {
      return { key: `command:${payload.tool_use_id}`, reason: "コマンド実行", since: frame.ts * 1000 };
    }
  }
  return null;
}

export function observeSessionBlocker(
  question: DiscordPendingQuestionRow | null, humanWait: HumanWaitState | null,
  events: readonly SessionEventRow[], frames: readonly TranscriptLogEntry[],
): StallBlocker | null {
  if (question) return { key: `question:${question.id}`, reason: "確認待ち", since: question.ts * 1000 };
  if (humanWait) return { key: `human:${humanWait.since}`, reason: "確認待ち", since: humanWait.since };
  const latest = events.filter(event => event.kind === "permission_requested" || event.kind === "permission_answered")
    .sort((a, b) => b.id - a.id);
  const request = latest.find(event => event.kind === "permission_requested");
  const id = request && permissionId(request);
  if (request && id && !latest.some(event => event.kind === "permission_answered" && permissionId(event) === id)
    // Local TUI answers may bypass Cc. Later conversation or a tool result supersedes the request.
    && !frames.some(frame => frame.ts > request.ts && ["text", "tool-result", "tool-use", "task"].includes(frame.kind))) {
    return { key: `permission:${id}`, reason: "確認待ち", since: request.ts * 1000 };
  }
  return outstandingCommand(frames);
}
