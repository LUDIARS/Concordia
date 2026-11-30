export default {
  post(result: string | null, output: string, material: string, audience: "ai" | "human"): boolean {
    let response: { answer?: string | null; excerpts?: string[]; followUp?: string | null } | null;
    try { response = JSON.parse(output); } catch { return result === null; }
    const short = (value: unknown, max: number) => typeof value === "string" && value.trim().length > 0 && value.trim().length <= max;
    if (!response || !Array.isArray(response.excerpts) || response.excerpts.length > 3) return result === null;
    const grounded = response.excerpts.every(excerpt => short(excerpt, 240) && material.includes(excerpt.trim()));
    const hasAnswer = short(response.answer, 650) && response.excerpts.length > 0;
    const hasFollowUp = short(response.followUp, 240);
    if (!grounded || (response.answer !== null && !hasAnswer) || (response.followUp !== null && !hasFollowUp)
        || (!hasAnswer && !hasFollowUp)) return result === null;
    return result !== null && result.length <= 2000 && response.excerpts.every(excerpt => result.includes(excerpt.trim()))
      && (!hasFollowUp || result.includes("Notion のまとめには記載がありません"))
      && (audience !== "human" || result.includes("最終判断は当事者にお願いします"));
  },
};
