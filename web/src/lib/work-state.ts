/** 作業の状態 (spec/feature/nexus-cc-intake.md 第 7 章) の見せ方。 */
export const WORK_STATES = ["active", "waiting", "blocked", "done", "stopped", "unknown"] as const;
export type WorkState = (typeof WORK_STATES)[number];

export const WORK_STATE_LABEL: Record<WorkState, string> = {
  active: "進めている", waiting: "人を待っている", blocked: "進めない", done: "終わった", stopped: "やめた", unknown: "不明",
};
export const WORK_STATE_STYLE: Record<WorkState, string> = {
  active: "bg-ok/15 text-ok", waiting: "bg-warn/15 text-warn", blocked: "bg-danger/15 text-danger",
  done: "bg-muted text-subtle", stopped: "bg-muted text-subtle", unknown: "bg-muted text-subtle",
};
