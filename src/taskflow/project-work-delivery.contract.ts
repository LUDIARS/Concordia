import type { WorkReceipt } from "./project-work-delivery.js";

export default {
  post(result: unknown, receipt: WorkReceipt | "legacy" | null, destination: string, revision: number): boolean {
    if (receipt === null || receipt === "legacy") return result === "deliver";
    if (destination !== receipt.destination || revision < receipt.revision) return result === "skip";
    if (revision === receipt.revision && receipt.delivered) return result === "skip";
    return result === "deliver";
  },
};
