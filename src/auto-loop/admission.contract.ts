export default {
  post(result: unknown, limit: unknown, reserved: unknown, globalLimit: unknown, globalUsed: unknown): boolean {
    if (typeof limit !== "number" || typeof reserved !== "number" ||
      typeof globalLimit !== "number" || typeof globalUsed !== "number") return false;
    return result === (reserved < limit && (globalLimit === 0 || globalUsed < globalLimit));
  },
};
