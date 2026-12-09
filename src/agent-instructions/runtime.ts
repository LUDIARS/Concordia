/**
 * 指令ブリッジの組み立て (spec/feature/agent-instructions-bridge.md)。 bootstrap から 1 回だけ呼ぶ。
 * DB・env・公開経由の鍵の読み出しをここで結線し、 ルートと sweeper へ渡す口を返す。
 *
 * @implements spec/feature/agent-instructions-bridge.md — 結線
 */

import type { DbPort } from "../db/port/types.js";
import type { AgentInstructionsDeps } from "../api/agent-instructions.js";
import { SqliteAgentInstructionStore } from "../db/agent-instructions-repo.js";
import { createChildLogger } from "../shared/logger.js";
import { readInstructionAccessConfig } from "./access-config.js";
import { createInstructionEventRelay, type InstructionEventListener } from "./instruction-events.js";
import { InstructionService } from "./instruction-service.js";
import { readInstructionIntakeToken } from "./instruction-token.js";
import { createInstructionAccessGate } from "./public-access.js";

export interface AgentInstructionsRuntime {
  routes: AgentInstructionsDeps;
  sweep: () => Promise<void>;
  /** 出来事の受け手 (Discord の「muse-指令」チャンネル) を差し込む。 null で外す (CC-INST-INV-08)。 */
  attachEvents: (listener: InstructionEventListener | null) => void;
  /** 「muse-指令」チャンネルとは別の受け手 (管制カードの dots の回答)。返り値で外す。 */
  subscribeEvents: (listener: InstructionEventListener) => () => void;
  /** 「muse-指令」チャンネルの登録投稿へ補足を返す (Muse の試遊結果の中継の状態)。 */
  note: (id: string, agent: string, text: string) => void;
  museEvidence: () => Promise<Awaited<ReturnType<SqliteAgentInstructionStore["evidence"]>> & { configured: boolean }>;
}

export function createAgentInstructionsRuntime(
  db: DbPort,
  env: Readonly<Record<string, string | undefined>>,
  /** 設定 `agent_instructions.intake_token` の復号済みの値を返す。 復号できなければ throw してよい (全部断る)。 */
  readIntakeToken: () => string | null,
): AgentInstructionsRuntime {
  const log = createChildLogger("agent-instructions");
  const config = readInstructionAccessConfig(env);
  if (config.problem) log.warn({ problem: config.problem }, "agent-instructions public host is ignored; tunnel headers still mark public requests");
  log.info({ publicHost: config.publicHost }, "agent-instructions public requests require the x-excubitor-token intake key");
  const store = new SqliteAgentInstructionStore(db);
  const events = createInstructionEventRelay({ warn: (detail, message) => log.warn(detail, message) });
  const service = new InstructionService({ store, events: (event) => events.emit(event) });
  const token = () => readInstructionIntakeToken(readIntakeToken);
  return {
    routes: {
      service,
      access: createInstructionAccessGate({ publicHost: config.publicHost, readToken: token }),
      log: { info: (detail, message) => log.info(detail, message), warn: (detail, message) => log.warn(detail, message) },
    },
    attachEvents: (listener) => events.attach(listener),
    subscribeEvents: (listener) => events.subscribe(listener),
    note: (id, agent, text) => events.emit({ kind: "note", id, agent, text }),
    museEvidence: async () => ({ configured: token().kind === "set", ...await store.evidence("muse") }),
    sweep: async () => {
      const { requeued, purged } = await service.sweep();
      if (requeued > 0 || purged > 0) log.info({ requeued, purged }, "agent instructions swept");
    },
  };
}
