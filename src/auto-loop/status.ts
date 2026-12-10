import type { Awaitable } from "../shared/awaitable.js";
import { AUTO_LOOP_REPORT_TIME, type Candidate } from "./policy.js";
import type { AutoLoopRepository } from "./repository.js";
import { classifyAutoLoopTasks, countAutoLoopStatus, emptyCounts } from "./status-policy.js";
import { categoryLabel } from "./scope-policy.js";

const REFRESH_MS = 15_000;

function statusCache<T>(load: () => Promise<T>, warn: (error: unknown) => void, now: () => number) {
  let value: T | undefined;
  let failed = false;
  let nextRefresh = -Infinity;
  let pending = false;
  return () => {
    if (!pending && now() >= nextRefresh) {
      pending = true;
      // Keep the request path independent of network latency, even on the first read.
      void Promise.resolve().then(load).then((result) => {
        value = result;
        failed = false;
      }).catch((error: unknown) => {
        failed = true;
        warn(error);
      }).finally(() => {
        pending = false;
        nextRefresh = now() + REFRESH_MS;
      });
    }
    return { value, state: failed ? "stale" as const : value === undefined ? "loading" as const : "ready" as const };
  };
}

export function createAutoLoopStatus(deps: {
  repository: AutoLoopRepository;
  projects(): Array<{ code: string; project: string }>;
  listTasks(): Promise<Candidate[]>;
  listCategories(): Promise<string[]>;
  limit(): Awaitable<number>;
  now(): number;
  warn(context: string, error: unknown): void;
}) {
  const tasks = statusCache(deps.listTasks, error => deps.warn("Actio status", error), deps.now);
  const categories = statusCache(deps.listCategories, error => deps.warn("Actio categories", error), deps.now);
  return {
    async hasCategory(label: string): Promise<boolean | undefined> {
      if ((await deps.repository.enabledCategories()).has(label)) return true;
      const catalog = categories();
      return catalog.value?.includes(label);
    },
    async read() {
      const taskSnapshot = tasks();
      const catalog = categories();
      const projectsEnabled = await deps.repository.enabled();
      const categoriesEnabled = await deps.repository.enabledCategories();
      const rows = await deps.repository.tasks("unclear", "approval", "implemented", "reserved", "delegated",
        "pr_submitted", "failed", "completed", "declined", "preflight_needed", "preconfirm", "stopping", "timed_out");
      const stampede = await deps.repository.stampede();
      const counts = countAutoLoopStatus(classifyAutoLoopTasks(taskSnapshot.value ?? [], rows, projectsEnabled, categoriesEnabled,
        stampede));
      const available = new Set(catalog.value);
      const labels = new Set([...available, ...categoriesEnabled, ...counts.categories.keys()]);
      return {
        projects: deps.projects().map(({ code, project }) => ({
          code, project, enabled: projectsEnabled.has(code), counts: counts.projects.get(code) ?? emptyCounts(),
        })),
        categories: [...labels].sort((a, b) => a.localeCompare(b, "ja")).map(label => ({
          label, enabled: categoriesEnabled.has(label), available: available.has(label) && categoryLabel(label) === label,
          counts: counts.categories.get(label) ?? emptyCounts(),
        })),
        stampede,
        totals: counts.total,
        slots: { used: await deps.repository.regressions.slotsUsed(), limit: await deps.limit() },
        reportTime: AUTO_LOOP_REPORT_TIME,
        timeZone: "Asia/Tokyo",
        tasksState: taskSnapshot.state,
        categoriesState: catalog.state,
      };
    },
  };
}

export type AutoLoopStatus = ReturnType<typeof createAutoLoopStatus>;
