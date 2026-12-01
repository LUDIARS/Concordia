export default {
  post(result: unknown, phase: unknown, answer: unknown): boolean {
    if (!result || typeof result !== "object" || !("phase" in result) || !("text" in result)) return false;
    if (!answer || typeof answer !== "object" || !("index" in answer) || !("text" in answer)) return false;
    return phase === "unclear"
      ? result.phase === "answered" && result.text === answer.text
      : result.phase === (answer.index === 0 ? "approved" : "declined");
  },
};
