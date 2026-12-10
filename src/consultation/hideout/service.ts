import type { Awaitable } from "../../shared/awaitable.js";
import { applyHideoutOperation, authorizeHideout, hideoutViewers, type Hideout, type HideoutDenial, type HideoutOperation, type HideoutUpdate } from "./policy.js";

interface HideoutStore {
  create(room: Pick<Hideout, "id" | "guildId" | "requesterId" | "viewers">): Awaitable<boolean>;
  find(id: string): Awaitable<Hideout | null>;
  findByChannel(guildId: string, channelId: string): Awaitable<Hideout | null>;
  needsRecovery(guildId: string): Awaitable<Hideout[]>;
  bindChannel(id: string, channelId: string): Awaitable<void>;
  open(id: string, messageId: string): Awaitable<void>;
  beginOperation(id: string, operation: HideoutOperation): Awaitable<boolean>;
  finishOperation(id: string, operation: HideoutOperation, next: HideoutUpdate): Awaitable<void>;
}

export interface HideoutChannelPort {
  approvers(): Promise<readonly string[]>;
  provision(room: Hideout, mayCreate: boolean): Promise<{ id: string; sendGuidance(): Promise<string> } | null>;
  apply(channelId: string, operation: HideoutOperation): Promise<"applied" | "member_missing" | "channel_missing">;
}

export type HideoutOperationError = HideoutDenial | "not_found" | "busy" | "channel_missing" | "member_missing";

export class HideoutService {
  // One queue per guild runtime also serializes first use of its category.
  private tail: Promise<void> = Promise.resolve();
  private stopping = false;

  constructor(private readonly store: HideoutStore, private readonly reportRecoveryError: (id: string) => void) {}

  start(port: HideoutChannelPort, input: { id: string; guildId: string; requesterId: string }): Promise<string | null> {
    return this.enqueue(async () => {
      const existing = await this.store.find(input.id);
      const mayCreate = !existing && await this.store.create({
        ...input, viewers: hideoutViewers(input.requesterId, await port.approvers()),
      });
      const room = await this.store.find(input.id);
      if (!room || room.guildId !== input.guildId || room.requesterId !== input.requesterId) return null;
      return this.provision(port, room, mayCreate);
    });
  }

  operate(port: HideoutChannelPort, input: {
    guildId: string; channelId: string; actorId: string; operation: HideoutOperation;
  }): Promise<HideoutOperationError | null> {
    return this.enqueue(async () => {
      let room = await this.store.findByChannel(input.guildId, input.channelId);
      if (!room) return "not_found";
      const denial = authorizeHideout(room, input.actorId, input.operation);
      if (denial) return denial;
      if (room.pending) {
        const sameOperation = JSON.stringify(room.pending) === JSON.stringify(input.operation);
        const error = await this.apply(port, room, room.pending);
        if (sameOperation || error === "channel_missing") return error;
        room = await this.store.findByChannel(input.guildId, input.channelId);
        if (!room) return "not_found";
        const refreshedDenial = authorizeHideout(room, input.actorId, input.operation);
        if (refreshedDenial) return refreshedDenial;
      }
      if (!await this.store.beginOperation(room.id, input.operation)) return "busy";
      return this.apply(port, room, input.operation);
    });
  }

  recover(port: HideoutChannelPort, guildId: string): Promise<void> {
    return this.enqueue(async () => {
      for (const room of await this.store.needsRecovery(guildId)) {
        if (this.stopping) break;
        try {
          if (room.status === "provisioning") {
            if (!await this.provision(port, room, false)) this.reportRecoveryError(room.id);
          } else if (room.pending && await this.apply(port, room, room.pending)) {
            this.reportRecoveryError(room.id);
          }
        } catch {
          // Keep the receipt for a future retry without exposing content from the room.
          this.reportRecoveryError(room.id);
        }
      }
    });
  }

  stop(): Promise<void> {
    this.stopping = true;
    return this.tail;
  }

  private async provision(port: HideoutChannelPort, room: Hideout, mayCreate: boolean): Promise<string | null> {
    if (room.status !== "provisioning") return room.channelId;
    const channel = await port.provision(room, mayCreate);
    if (!channel) return null;
    await this.store.bindChannel(room.id, channel.id);
    await this.store.open(room.id, await channel.sendGuidance());
    return channel.id;
  }

  private async apply(port: HideoutChannelPort, room: Hideout, operation: HideoutOperation): Promise<HideoutOperationError | null> {
    if (!room.channelId) return "channel_missing";
    const result = await port.apply(room.channelId, operation);
    if (result === "channel_missing") return result;
    await this.store.finishOperation(room.id, operation, result === "applied" ? applyHideoutOperation(room, operation) : room);
    return result === "applied" ? null : result;
  }

  private enqueue<T>(perform: () => Promise<T>): Promise<T> {
    const result = this.tail.then(() => {
      if (this.stopping) throw new Error("hideout runtime stopped");
      return perform();
    });
    this.tail = result.then(() => undefined, () => undefined);
    return result;
  }
}
