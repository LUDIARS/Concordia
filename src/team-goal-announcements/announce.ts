import { createHash } from "node:crypto";
import { deliveryDecision, goalMessage, type GoalMessage, type GoalReceipt } from "./policy.js";

export interface GoalDeliveryKey {
  guildId: string;
  teamId: string;
  requestKey: string;
}

export interface GoalDeliveryStore {
  /** Atomically claim a new key or return the previous reservation. */
  reserve(key: GoalDeliveryKey, fingerprint: string): Promise<GoalReceipt | null>;
  confirm(key: GoalDeliveryKey, messageId: string): Promise<void>;
}

export type GoalAnnouncementResult =
  | { status: "sent" | "already_sent"; messageId: string }
  | { status: "invalid_body" | "unavailable" | "conflict" | "unknown" };

export async function announceTeamGoal(
  key: GoalDeliveryKey,
  target: { channelId: string; roleId: string; send(message: GoalMessage): Promise<string> },
  body: string,
  store: GoalDeliveryStore,
  isActive: () => boolean,
): Promise<GoalAnnouncementResult> {
  const nonce = createHash("sha256").update(JSON.stringify(["team-goal", key.guildId, key.teamId, key.requestKey]))
    .digest("hex").slice(0, 25);
  const message = goalMessage(target.roleId, body, nonce);
  if (!message) return { status: "invalid_body" };
  if (!isActive()) return { status: "unavailable" };
  const fingerprint = createHash("sha256").update(JSON.stringify([target.channelId, message.content])).digest("hex");
  const decision = deliveryDecision(await store.reserve(key, fingerprint), fingerprint);
  if (decision.status === "already_sent") return decision;
  if (decision.status !== "send") return { status: decision.status };
  try {
    const messageId = await target.send(message);
    await store.confirm(key, messageId);
    return { status: "sent", messageId };
  } catch {
    // Discord may have accepted the message before the response or receipt was lost.
    return { status: "unknown" };
  }
}
