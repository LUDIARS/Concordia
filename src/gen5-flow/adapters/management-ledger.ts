/**
 * 変更列 (management_events) の読み書きを送り手の口に写す (spec/feature/gen5-flow-driver.md)。
 * 書くのは所有者 (ManagementService) の内部記録の口だけ。 表を直接書き換えない。
 */
import type { ManagementEvent } from "../../management/domain.js";
import type { InternalEventInput } from "../../management/service.js";
import { CC_SOURCE } from "../domain/steps.js";
import type { Gen5EventWriter, Gen5ObservedEvent, Gen5StageLedger } from "../application/driver-ports.js";

export interface ManagementEventLookup {
  findEventByKey(key: string): Promise<ManagementEvent | null>;
  latestEventOfKind(project: string, source: string, kind: string): Promise<ManagementEvent | null>;
}

export function toGen5ObservedEvent(event: ManagementEvent): Gen5ObservedEvent {
  return {
    event_key: event.event_key, source: event.source, kind: event.kind, project_code: event.project_code,
    target_key: event.target_key, origin: event.origin, summary: event.summary, ref_url: event.ref_url,
  };
}

export class ManagementStageLedger implements Gen5StageLedger {
  constructor(private readonly events: ManagementEventLookup) {}

  async latestSummary(projectCode: string, kind: string): Promise<string | null> {
    return (await this.events.latestEventOfKind(projectCode, CC_SOURCE, kind))?.summary ?? null;
  }

  async hasEvent(eventKey: string): Promise<boolean> {
    return (await this.events.findEventByKey(eventKey)) !== null;
  }

  async findEvent(eventKey: string): Promise<Gen5ObservedEvent | null> {
    const event = await this.events.findEventByKey(eventKey);
    return event ? toGen5ObservedEvent(event) : null;
  }
}

export class ManagementEventWriter implements Gen5EventWriter {
  constructor(private readonly service: { recordInternalEvent(input: InternalEventInput): Promise<boolean> }) {}

  record(input: InternalEventInput): Promise<boolean> {
    return this.service.recordInternalEvent(input);
  }
}
