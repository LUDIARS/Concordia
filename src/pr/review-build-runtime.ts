import { createHash } from "node:crypto";
import { dispatchPlatformBuild, type SavedBuildRequest } from "./dispatch-platform-build.js";
import type { BuildDispatchResult } from "./excubitor-build-dispatch.js";
import { reviewBuildFollowup, selectReviewBuilds, type ReviewBuildProfile } from "./review-build-policy.js";
import type { PendingReviewBuild, reviewBuildStore } from "./review-build-store.js";
import type { RevisorLocalPrSummary } from "./revisor-local-pr-types.js";
import { planBuildPlatforms } from "./build-platform-policy.js";

interface ReviewBuildDeps {
  profiles: readonly ReviewBuildProfile[];
  store: ReturnType<typeof reviewBuildStore>;
  changedPaths(pr: RevisorLocalPrSummary, cwd: string): Promise<readonly string[]>;
  exportRequest(pr: RevisorLocalPrSummary, cwd: string, profile: ReviewBuildProfile, runId: string):
    Promise<SavedBuildRequest & { expiresAt: string }>;
  dispatch(requestId: string): Promise<BuildDispatchResult>;
  reconcile(requestId: string): Promise<BuildDispatchResult>;
  notify(sessionId: string | null, text: string): void | Promise<void>;
  warn(message: string): void;
  now?: () => number;
}

function buildResultText(build: PendingReviewBuild, result: BuildDispatchResult | { status: "expired_result_unknown" }): string {
  const classification = result.status === "ingested" ? result.verdict.classification : "";
  const status = ["passed", "failed", "not_executed", "duplicate"].includes(classification) ? classification : result.status;
  const reason = "reason" in result && result.reason && /^[a-z0-9_]{1,100}$/.test(result.reason) ? " (" + result.reason + ")" : "";
  return `PR #${build.number} ${build.headSha.slice(0, 12)} の ${build.os} ビルド ${status}${reason}。実行者報告 (executor-reported)。依頼 ID ${build.requestId}`;
}

/** Supplemental build use case. Revisor review and merge state are read-only here. */
export function createReviewBuildRuntime(deps: ReviewBuildDeps) {
  const active = new Set<string>();
  const now = deps.now ?? Date.now;
  let controller: AbortController | undefined;

  async function finish(id: string, build: PendingReviewBuild, result: BuildDispatchResult | { status: "expired_result_unknown" }) {
    await deps.notify(build.sessionId, buildResultText(build, result));
    await deps.store.finish(id);
  }

  async function reconcilePending(signal: AbortSignal) {
    for (const id of await deps.store.list()) {
      if (signal.aborted) break;
      if (active.has(id)) continue;
      active.add(id);
      try {
        const build = await deps.store.read(id);
        if (!build || signal.aborted) continue;
        const result = await deps.reconcile(build.requestId);
        if (signal.aborted) break;
        if (result.status !== "unavailable" && reviewBuildFollowup(result.status) === "notify") {
          await finish(id, build, result);
        } else if (now() >= Date.parse(build.expiresAt)) {
          await finish(id, build, { status: "expired_result_unknown" });
        }
      } catch {
        deps.warn("OS build reconciliation failed");
      } finally {
        active.delete(id);
      }
    }
  }

  async function submit(pr: RevisorLocalPrSummary, cwd: string, signal: AbortSignal) {
    const repositoryProfiles = deps.profiles.filter(profile => profile.repository.toLowerCase() === pr.repository.toLowerCase());
    if (planBuildPlatforms(pr.repository, repositoryProfiles.map(profile => profile.os)).remote.length === 0) return;
    const targets = selectReviewBuilds(pr.repository, repositoryProfiles, await deps.changedPaths(pr, cwd));
    const headSha = pr.headSha;
    if (!targets.length) return;
    if (!headSha || !/^[a-f0-9]{40}$/.test(headSha)) throw new Error("review_build_head_missing");
    for (const profile of targets) {
      if (signal.aborted) return;
      const id = "cc-" + createHash("sha256").update(JSON.stringify([pr.repository.toLowerCase(), pr.id, headSha, profile.os]))
        .digest("hex").slice(0, 40);
      if (active.has(id)) continue;
      active.add(id);
      try {
        if (!await deps.store.claim(id) || signal.aborted) continue;
        const request = await deps.exportRequest(pr, cwd, profile, id);
        const build = {
          requestId: request.requestId, expiresAt: request.expiresAt, sessionId: pr.sessionId ?? null,
          number: pr.number, headSha, os: profile.os,
        };
        await deps.store.record(id, build);
        if (signal.aborted) continue;
        const result = await dispatchPlatformBuild(pr.repository, [profile.os], request, deps.dispatch);
        if (result.status === "skipped") throw new Error("review_build_request_mismatch");
        if (!signal.aborted && result.status !== "unavailable" && reviewBuildFollowup(result.status) === "notify") {
          await finish(id, build, result);
        }
      } catch {
        deps.warn("OS build export or dispatch failed");
        if (!signal.aborted) await deps.notify(pr.sessionId ?? null, `PR #${pr.number} ${headSha.slice(0, 12)} の ${profile.os} ビルドで依頼の作成または配送に失敗しました。`);
      } finally {
        active.delete(id);
      }
    }
  }

  return {
    async submitted(pr: RevisorLocalPrSummary, cwd: string): Promise<void> {
      if (controller) await submit(pr, cwd, controller.signal);
    },
    start() {
      const owner = new AbortController();
      controller = owner;
      let timer: ReturnType<typeof setTimeout> | undefined;
      const sweep = async () => {
        try {
          await reconcilePending(owner.signal);
        } catch {
          deps.warn("OS build pending requests could not be read");
        } finally {
          if (!owner.signal.aborted) timer = setTimeout(() => { void sweep(); }, 30_000);
        }
      };
      timer = setTimeout(() => { void sweep(); }, 0);
      return { stop: () => {
        owner.abort();
        if (controller === owner) controller = undefined;
        clearTimeout(timer);
      } };
    },
  };
}
