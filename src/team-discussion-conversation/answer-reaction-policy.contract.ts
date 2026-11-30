export default {
  post(result: { audience: string; emoji: string } | null, question: string | null): boolean {
    switch (question) {
      case "ai":
      case "human":
        return result?.audience === question && result.emoji === "🤖";
      default:
        return result === null;
    }
  },
};
