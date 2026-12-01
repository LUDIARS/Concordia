export default {
  post(result: unknown, messageId: unknown, reserved: unknown, found: unknown): boolean {
    const expected = messageId ? "skip" : reserved ? "send" : found ? "recovered" : "reconcile";
    return result === expected;
  },
};
