export default {
  post(result: string[] | null, value: unknown, reservedNames: ReadonlySet<string>): boolean {
    if (!Array.isArray(value) || value.length > 20) return result === null;
    const expected: string[] = [];
    for (const input of value) {
      if (typeof input !== "string") return result === null;
      const name = input.trim();
      if (name.length < 1 || name.length > 100 || reservedNames.has(name) || expected.includes(name)) {
        return result === null;
      }
      expected.push(name);
    }
    return result !== null && result.length === expected.length
      && result.every((name, index) => name === expected[index]);
  },
};
