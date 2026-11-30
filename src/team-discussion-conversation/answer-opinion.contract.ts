export default {
  post(result: string | null, value: unknown, audience: "ai" | "human"): boolean {
    if (audience !== "ai" || typeof value !== "string" || !value.trim() || value.trim().length > 240) {
      return result === null;
    }
    return result === `AI の意見\n${value.trim()}`;
  },
};
