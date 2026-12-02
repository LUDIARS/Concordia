export default {
  post(result: string | null, text: string, phrases: string[], followup: boolean): boolean {
    const normalized = text.normalize("NFKC").replace(/\s+/gu, " ").replace(/^[\s\p{P}]+/u, "").toLowerCase();
    if (!followup && !phrases.some(phrase => {
      const cue = phrase.normalize("NFKC").replace(/\s+/gu, " ").replace(/^[\s\p{P}]+|[\s\p{P}]+$/gu, "").toLowerCase();
      return cue.length > 0 && normalized.startsWith(cue);
    })) return result === null;
    return result === null || typeof result === "string";
  },
};
