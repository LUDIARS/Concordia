export default {
  post(result: boolean, presented: string | null | undefined, configured: string | null | undefined): boolean {
    const supplied = typeof presented === "string" ? presented.trim() : "";
    const expected = typeof configured === "string" ? configured : "";
    if (!expected || expected.length < 32 || !supplied) {
      return result === false;
    }
    return result === (supplied === expected);
  },
};
