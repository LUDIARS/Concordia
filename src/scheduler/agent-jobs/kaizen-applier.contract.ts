export default {
  post(
    result: {
      proposals: ReadonlyArray<{
        index: number;
        input: {
          kind: string;
          sourceKey: string;
          project: string;
          title: string;
          body: string;
          originRef: string;
          issuer: string;
        };
      }>;
      judgments: ReadonlyArray<{
        index: number;
        input: { key: string; project: string | null; summary: string };
      }>;
      rejected: number;
    },
    record: { id: string; agent: string },
    allowedProjects: ReadonlySet<string>,
    job: string,
  ): boolean {
    if (!result || !Array.isArray(result.proposals) || !Array.isArray(result.judgments)) return false;
    if (typeof result.rejected !== "number" || result.rejected < 0) return false;
    const seen = new Set<string>();
    for (const entry of result.proposals) {
      const p = entry.input;
      if (p.kind !== "kaizen-fix") return false;
      if (!/^kaizen-[a-f0-9]{64}-\d+$/.test(p.sourceKey)) return false;
      if (!allowedProjects.has(p.project)) return false;
      if (!p.title.trim() || !p.body.trim()) return false;
      if (p.originRef !== record.id || p.issuer !== record.agent) return false;
      if (job === "deps-sweep-daily") {
        const identity = JSON.stringify([p.project, p.body]);
        if (seen.has(identity)) return false;
        seen.add(identity);
      }
    }
    for (const entry of result.judgments) {
      const j = entry.input;
      if (!/^kaizen-[a-f0-9]{64}-\d+$/.test(j.key)) return false;
      if (j.project === null || !allowedProjects.has(j.project)) return false;
      if (!j.summary.trim()) return false;
    }
    return true;
  },
};
