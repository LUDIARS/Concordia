import { TRIAGE_LABEL, type TriageCategory } from "./triage-policy.js";

export interface TriageProjectReport {
  project: string;
  error?: "timeout" | "unavailable";
  entries: Array<{ id: string; title: string; category: TriageCategory; reason: string }>;
}
export interface TriageReport {
  date: string;
  projects: TriageProjectReport[];
  discoveryFailed: boolean;
  proposalCount: number;
}

export function summarizeTriage(report: TriageReport, includeReviewDetails = true): string {
  const entries = report.projects.flatMap(project => project.entries);
  const unavailable = report.projects.filter(project => project.error).length;
  const counts = (rows: TriageProjectReport["entries"]): string => Object.entries(TRIAGE_LABEL)
    .map(([key, label]) => `${label} ${rows.filter(row => row.category === key).length} 件`).join(" / ");
  const coverage = report.discoveryFailed ? "プロジェクト一覧を取得できず、対象件数は不明。"
    : `取得失敗・時間切れ ${unavailable} / ${report.projects.length} プロジェクト。`;
  return [
    `Actio 朝の棚卸し ${report.date} (JST)`,
    `取得済み未着手 ${entries.length} 件。整理案 ${report.proposalCount} 件。 ${coverage}`,
    counts(entries),
    ...report.projects.flatMap(project => [
      `\n[${project.project}] ${project.error ? (project.error === "timeout" ? "時間切れ" : "取得失敗") : counts(project.entries)}`,
      ...project.entries.filter(row => includeReviewDetails || row.category !== "review")
        .map(row => `- [${TRIAGE_LABEL[row.category]}] actio:${row.id} ${row.title.replace(/[\r\n]+/g, " ")} — ${row.reason}`),
    ]),
  ].join("\n");
}
