export default {
  post(result: unknown, previous: unknown, answer: unknown): boolean {
    if ((previous !== null && typeof previous !== "string") || typeof answer !== "string") return false;
    return result === (previous && answer ? `${previous}\n${answer}` : previous || answer);
  },
};
