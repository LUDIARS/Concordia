import type { GoalReceipt, deliveryDecision } from "./policy.js";

export default {
  post(result: ReturnType<typeof deliveryDecision>, receipt: GoalReceipt | null, fingerprint: string): boolean {
    if (!receipt) return result.status === "send";
    if (receipt.fingerprint !== fingerprint) return result.status === "conflict";
    if (!receipt.messageId) return result.status === "unknown";
    return result.status === "already_sent" && result.messageId === receipt.messageId;
  },
};
