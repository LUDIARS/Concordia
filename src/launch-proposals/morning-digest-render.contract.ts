const LIVE_MENTION_PATTERN = /@(?:everyone|here)\b|<@[!&]?\d+>/i;
const KIND_LABELS = {
  "owner-task": "本人のタスク",
  "kaizen-fix": "カイゼン",
  "agent-request": "出し手の依頼",
} as const;

export default {
  post(
    result: string,
    input: {
      proposals: ReadonlyArray<{ kind: string; title: string }>;
      counts?: Readonly<Partial<Record<keyof typeof KIND_LABELS, number>>>;
      dateKey: string;
      controlUrl: string;
    },
  ): boolean {
    if (typeof result !== "string" || result.length === 0) return false;
    if (result.length > 1900) return false;
    if (LIVE_MENTION_PATTERN.test(result)) return false;
    if (!result.includes("朝の確認")) return false;
    if (!result.includes(input.dateKey)) return false;
    for (const kind of Object.keys(KIND_LABELS) as Array<keyof typeof KIND_LABELS>) {
      const count = input.counts?.[kind] ?? input.proposals.filter((proposal) => proposal.kind === kind).length;
      if (!result.includes(`${KIND_LABELS[kind]}: ${count} 件`)) return false;
    }
    const url = URL.parse(input.controlUrl.trim());
    const validLink = url && /^https?:$/.test(url.protocol) && !url.username && !url.password
      && url.pathname === "/control" && !url.search && !url.hash && url.href.length <= 512;
    return result.endsWith(validLink
      ? `Web で確認・実行・見送り: <${url.href}>`
      : "Web の /control から確認・実行・見送りできます。");
  },
};
