export default {
  post(result: unknown, value: unknown): boolean {
    const isObject = value !== null && typeof value === "object" && !Array.isArray(value);
    return result === (isObject && "enabled" in value && typeof value.enabled === "boolean" ? value.enabled : null);
  },
};
