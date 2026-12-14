/**
 * Gen5 の 8 ステップとシグナル、 サービスの対応表 (spec/feature/gen5-flow-status.md CC-GEN5-STATUS-01/04)。
 *
 * シグナルは `source:kind`。 `merge-return:*` だけは変更列ではなく再試遊の受付台帳から作る。
 * 受付担当の 9 工程ラベル (src/desk/gen5-stage.ts、 CC-DESK-GEN5) とは別物。
 */

export type Gen5StepId = 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8;

export interface Gen5StepDefinition {
  id: Gen5StepId;
  name: string;
  owner: string;
  signals: readonly string[];
  stalledAfterMinutes: number;
}

/** 受付台帳から作るシグナル。 どの status の記録もマージの観測、 queued は再試遊の払い出し。 */
export const MERGE_RETURN_SOURCE = "merge-return";
export const MERGE_OBSERVED_SIGNAL = `${MERGE_RETURN_SOURCE}:observed`;
export const MERGE_QUEUED_SIGNAL = `${MERGE_RETURN_SOURCE}:queued`;

/** Cc 自身が積む Gen5 の記録 (spec/feature/gen5-flow-driver.md)。 */
export const CC_SOURCE = "cc";
export const GEN5_STAGE_KIND = "gen5-stage";
export const GEN5_CYCLE_KIND = "gen5-cycle";
export const GEN5_PROPOSAL_KIND = "gen5-proposal";
export const GEN5_TRIAGE_KIND = "gen5-triage";
export const GEN5_RELAYED_KIND = "gen5-relayed";
export const GEN5_ACTIO_TASK_KIND = "gen5-actio-task";
export const GEN5_IMPLEMENT_STARTED_KIND = "gen5-implement-started";
export const GEN5_REVIEW_STARTED_KIND = "gen5-review-started";
export const GEN5_REVIEW_VERDICT_KIND = "gen5-review-verdict";
export const GEN5_REPLAY_STARTED_KIND = "gen5-replay-started";

const cc = (kind: string): string => `${CC_SOURCE}:${kind}`;

export const GEN5_STEPS: readonly Gen5StepDefinition[] = [
  { id: 1, name: "自動で遊ぶ", owner: "Ingenium", signals: ["ig:playtest-review", "vo:ai-playtest-review"], stalledAfterMinutes: 1440 },
  { id: 2, name: "感想", owner: "Ingenium（Voluptas の一時代行）",
    signals: ["ig:feedback-stacked", "vo:playtest-judgment", "cf:comment", "cf:reply", "cf:ai-summary", "cf:rating"], stalledAfterMinutes: 1440 },
  { id: 3, name: "議論", owner: "Discutere", signals: ["di:discussion-concluded", "di:improvement_proposal"], stalledAfterMinutes: 1440 },
  { id: 4, name: "改善の提案", owner: "AI",
    signals: ["di:improvement_proposal", cc(GEN5_PROPOSAL_KIND), cc(GEN5_TRIAGE_KIND)], stalledAfterMinutes: 720 },
  { id: 5, name: "試作の流れ管理", owner: "Conflux",
    signals: [cc(GEN5_RELAYED_KIND), "cf:tide-closed", "cf:build", "cf:playtest", "cf:adoption"], stalledAfterMinutes: 1440 },
  { id: 6, name: "スプリント自走", owner: "Actio", signals: [cc(GEN5_ACTIO_TASK_KIND), "terpsichore:sprint-decision"], stalledAfterMinutes: 2880 },
  { id: 7, name: "実装・審査・取り込み", owner: "Cc セッション → Anatomia・Augur → Revisor",
    signals: [cc(GEN5_IMPLEMENT_STARTED_KIND), cc(GEN5_REVIEW_STARTED_KIND), cc(GEN5_REVIEW_VERDICT_KIND)], stalledAfterMinutes: 1440 },
  { id: 8, name: "再試遊", owner: "Revisor マージ → Ingenium",
    signals: [MERGE_OBSERVED_SIGNAL, MERGE_QUEUED_SIGNAL, cc(GEN5_REPLAY_STARTED_KIND)], stalledAfterMinutes: 1440 },
];

/** どのステップのシグナルにもしない記録 (段階の切り替わりと周回そのもの)。 */
export const GEN5_BOOKKEEPING_SIGNALS: readonly string[] = [cc(GEN5_STAGE_KIND), cc(GEN5_CYCLE_KIND)];

/** Excubitor の catalog コード → そのサービスが担うステップ。 */
export const GEN5_SERVICES: ReadonlyArray<{ code: string; steps: readonly Gen5StepId[] }> = [
  { code: "ingenium", steps: [1, 2, 8] },
  { code: "discutere", steps: [3] },
  { code: "concordia", steps: [4, 7, 8] },
  { code: "conflux", steps: [5] },
  { code: "actio", steps: [6] },
  { code: "anatomia", steps: [7] },
  { code: "augur", steps: [7] },
  { code: "revisor", steps: [7] },
];

export function signalKey(source: string, kind: string): string {
  return `${source}:${kind}`;
}

/**
 * シグナルが動かすステップ (段階の切り替わりの判定に使う)。 2 つのステップにあるシグナル
 * (`di:improvement_proposal` は 3 と 4) は後のステップとする (状態の判定で同時刻なら後のステップを current にするのと同じ)。
 * 表に無い・段階と周回の記録は null。
 */
export function stepOfSignal(source: string, kind: string, steps: readonly Gen5StepDefinition[] = GEN5_STEPS): Gen5StepId | null {
  const key = signalKey(source, kind);
  if (GEN5_BOOKKEEPING_SIGNALS.includes(key)) return null;
  let found: Gen5StepId | null = null;
  for (const step of steps) if (step.signals.includes(key) && (found === null || step.id > found)) found = step.id;
  return found;
}
