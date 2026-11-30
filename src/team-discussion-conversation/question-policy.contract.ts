export default {
  post(result: unknown, output: string, ok: boolean): boolean {
    const label = output.trim();
    if (!ok || !["ai", "human", "none"].includes(label)) return result === null;
    return result === label;
  },
};
