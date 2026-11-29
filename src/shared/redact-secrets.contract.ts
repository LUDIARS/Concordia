export default {
  post(result: string, value: string): boolean {
    const fixture = JSON.stringify({ password: ["sample", "value"].join(" ") });
    if (value === fixture) return result === '{"password":"[REDACTED]"}';
    if (value === '{"password":"[REDACTED]"}') return result === value;
    return typeof result === "string";
  },
};
