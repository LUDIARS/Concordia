/**
 * Provider registry. provider name → AgentProvider 実装.
 */

import type { ProviderName } from "../shared/types.js";
import type { AgentProvider } from "./types.js";
import { claudeCodeProvider } from "./claude-code.js";
import { geminiCliProvider } from "./gemini-cli.js";
import { codexCliProvider } from "./codex-cli.js";

const PROVIDERS: Record<ProviderName, AgentProvider | null> = {
  "claude-code": claudeCodeProvider,
  "gemini-cli": geminiCliProvider,
  "codex-cli": codexCliProvider,
  // antigravity-cli (Lictor の agy) は transcript / recovery 解析を持たない。 null で degrade する。
  "antigravity-cli": null,
  "grok-cli": null,
  // codex-sdk (Satelles) は codex app-server を直接話すので、CLI 固有の
  // recovery / rollout 走査を持たない。null で degrade する。
  "codex-sdk": null,
  // local-llm (Lictor ネイティブ local-agent) は専用の AgentProvider 実装を持たない
  // (recovery 等の CLI 固有処理が無いため)。 unknown と同様 null で degrade する。
  "local-llm": null,
  // consult-api (Cc が API を直接呼ぶ相談) は CLI を持たない。 recovery 等は無いので null。
  "consult-api": null,
  unknown: null,
};

export function getProvider(name: ProviderName | string): AgentProvider | null {
  return PROVIDERS[name as ProviderName] ?? null;
}

export type { AgentProvider, RecoveryInfo } from "./types.js";
