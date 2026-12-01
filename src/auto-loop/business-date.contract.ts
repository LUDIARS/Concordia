export default {
  post(result: unknown, now: unknown): boolean {
    if (typeof result !== "string" || typeof now !== "number") return false;
    const start = Date.parse(`${result}T04:00:00+09:00`);
    return start <= now && now < start + 86_400_000;
  },
};
