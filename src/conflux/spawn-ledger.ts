/**
 * Conflux の起動 (`POST /v1/conflux/spawn`) の結果を Cc の変更列に積む形 (spec/feature/conflux-integration.md CC-CF-INV-05)。
 * D21: 受け渡しは Cc を通り、 Cc の記録に残す。 書き込みは ManagementService の内部記録の口 (source `cc`) だけを使う。
 */
import { createHash } from "node:crypto";
import type { InternalEventInput } from "../management/service.js";
import type { SpawnInput } from "./models.js";

export type SpawnLaunchOutcome = "started" | "failed" | "uncertain";

export const CONFLUX_SPAWN_KINDS: Readonly<Record<SpawnLaunchOutcome, string>> = {
  started: "conflux-spawn-started",
  failed: "conflux-spawn-failed",
  uncertain: "conflux-spawn-uncertain",
};

const OUTCOME_LABELS: Readonly<Record<SpawnLaunchOutcome, string>> = {
  started: "起動した",
  failed: "起動を断られた",
  uncertain: "起動結果が不明",
};

const SUMMARY_TITLE_LIMIT = 200;

/** 同じ依頼キー・同じ結果は 1 件だけ (event_key で冪等)。 キーは依頼キーの digest で、 依頼キーの文字種に依らない。 */
export function confluxSpawnEvent(input: SpawnInput, outcome: SpawnLaunchOutcome): InternalEventInput {
  const kind = CONFLUX_SPAWN_KINDS[outcome];
  const digest = createHash("sha256").update(input.idempotency_key).digest("hex").slice(0, 24);
  const title = input.title.length > SUMMARY_TITLE_LIMIT ? `${input.title.slice(0, SUMMARY_TITLE_LIMIT)}…` : input.title;
  return {
    event_key: `cc:${kind}:${digest}`,
    kind,
    project_code: input.project_code,
    target_key: input.selection.workBranch || null,
    origin: "system",
    summary: `Conflux の実装依頼を${OUTCOME_LABELS[outcome]}: ${title} (依頼者 ${input.requested_by}、作業ブランチ ${input.selection.workBranch})`,
  };
}
