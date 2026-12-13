/**
 * Gen5 の流れの状態の組み立て (spec/feature/gen5-flow-status.md)。 bootstrap が呼ぶ。
 * 保存する表・timer・socket は持たないので、 停止処理は要らない。
 */
import { ExcubitorClient } from "../excubitor/client.js";
import { ManagementRepository } from "../management/repository.js";
import { MergeReturnRepository } from "../conflux/merge-return-repository.js";
import type { DbQueryable } from "../db/port/types.js";
import type { ActioBinding } from "../taskflow/actio-binding.js";
import type { ActioBindingScope } from "../taskflow/actio-binding-scope.js";
import type { ActioTransport } from "../taskflow/actio-transport.js";
import { Gen5StatusService } from "./application/project-status.js";
import type { Gen5ProjectRegistry, Gen5SourceErrorCode } from "./application/ports.js";
import { StoredGen5SignalSource } from "./adapters/signal-source.js";
import { ExcubitorGen5Services } from "./adapters/excubitor-services.js";
import { ActioGen5Tasks } from "./adapters/actio-tasks.js";

/** 状態の 1 回の読み取りで Excubitor を待つ上限。 既定のクライアント (120 秒) は使わない。 */
const EXCUBITOR_TIMEOUT_MS = 5_000;

export function createGen5StatusService(input: {
  db: DbQueryable;
  projects: Gen5ProjectRegistry;
  actioTransport: Pick<ActioTransport, "request">;
  actioBindings: (scope?: ActioBindingScope) => Promise<readonly ActioBinding[]>;
  warn: (source: string, code: Gen5SourceErrorCode) => void;
  excubitor?: Pick<ExcubitorClient, "listServices">;
  now?: () => number;
}): Gen5StatusService {
  return new Gen5StatusService({
    projects: input.projects,
    signals: new StoredGen5SignalSource(new ManagementRepository(input.db), new MergeReturnRepository(input.db)),
    services: new ExcubitorGen5Services(input.excubitor ?? new ExcubitorClient({ timeoutMs: EXCUBITOR_TIMEOUT_MS })),
    actio: new ActioGen5Tasks(input.actioTransport, input.actioBindings),
    now: input.now ?? Date.now,
    warn: input.warn,
  });
}
