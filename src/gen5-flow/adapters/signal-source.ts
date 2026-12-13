/**
 * 変更列 (management_events) と再試遊の受付台帳 (merge_playtest_returns) からシグナルを読む
 * (spec/feature/gen5-flow-status.md CC-GEN5-STATUS-01/03)。 所有者のリポジトリの読み取りメソッドだけを使う。
 */
import type { ManagementEvent } from "../../management/domain.js";
import type { ProjectCodeCandidate } from "../../playtest-review/project-code.js";
import { eventProjectAliases, mergeReturnSignals, type Gen5Signal, type MergeReturnFact } from "../domain/status.js";
import type { Gen5SignalSource } from "../application/ports.js";

export interface ManagementEventReader {
  latestEventsBySourceKind(projects: readonly string[]): Promise<ManagementEvent[]>;
  eventProjectCodes(): Promise<string[]>;
}

export interface MergeReturnReader {
  latestForProject(projectCode: string): Promise<{ any: MergeReturnFact | null; queued: MergeReturnFact | null }>;
}

/** Postgres の bigint は文字列で返ることがあるので数に揃える。 */
function toSignal(event: ManagementEvent): Gen5Signal {
  return {
    seq: Number(event.seq),
    source: event.source,
    kind: event.kind,
    summary: event.summary,
    observed_at: Number(event.observed_at),
    received_at: Number(event.created_at),
  };
}

function normalizeFact(fact: MergeReturnFact | null): MergeReturnFact | null {
  return fact ? { ...fact, observed_at: Number(fact.observed_at) } : null;
}

export class StoredGen5SignalSource implements Gen5SignalSource {
  constructor(private readonly events: ManagementEventReader, private readonly mergeReturns: MergeReturnReader) {}

  async signals(projectCode: string, registered: readonly ProjectCodeCandidate[]): Promise<Gen5Signal[]> {
    const aliases = eventProjectAliases(projectCode, await this.events.eventProjectCodes(), registered);
    const [events, latest] = await Promise.all([
      this.events.latestEventsBySourceKind(aliases),
      this.mergeReturns.latestForProject(projectCode),
    ]);
    return [
      ...events.map(toSignal),
      ...mergeReturnSignals({ any: normalizeFact(latest.any), queued: normalizeFact(latest.queued) }),
    ];
  }
}
