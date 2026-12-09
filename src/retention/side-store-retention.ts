/**
 * 本体の DB とは別の 4 つの保管庫 (src/db/side-store/side-stores.ts) の保存期間と、 掃除の手順の一覧
 * (spec/data/log-retention.md §8。 持ち主の決定 2026-12-10)。
 *
 * 期間は spec で決めた値で、 env では変えない (組織キー予算の §7.1 と同じ扱い)。
 *
 * 掃除は本体の夜の掃除 (retention-runtime.ts) の 1 周期の中で行う。 保管庫のファイルが無ければ開かない (作らない)。
 * 開いた保管庫は、 手順の後に WAL を切り詰めてから閉じる。 観測の run が消えた後は、 本体の DB に残った配達の対応
 * (Discord の設定の key-value) も消す。
 *
 * SRP: 期間と手順の一覧と、 保管庫を開いて閉じる順序だけ。 SQL は各保管庫の repo。
 */

import { join } from "node:path";

import { CloudObservationDeliveryMapRepo } from "../cloud-observation/delivery-map-repo.js";
import { openObservationDb } from "../cloud-observation/observation-db.js";
import { ObservationRetentionRepo } from "../cloud-observation/retention-repo.js";
import { openAwsJournalDb } from "../cloud-work/aws-journal-db.js";
import { AwsJournalRetentionRepo } from "../cloud-work/aws-journal-retention.js";
import { openColabJournalDb } from "../cloud-work/colab-journal-db.js";
import { ColabJournalRetentionRepo } from "../cloud-work/colab-journal-retention.js";
import { truncateSideDbWal } from "../db/side-store/side-db.js";
import { pathExists } from "../db/side-store/path-exists.js";
import type { DbPort, DbQueryable } from "../db/port/types.js";
import { openGlabUnityHubDb } from "../glab-unity-hub/adapters/hub-db.js";
import { GlabUnityHubRetentionRepo } from "../glab-unity-hub/adapters/retention-repo.js";
import type { RetentionDbStep } from "./retention-sweep.js";

/** 保存期間 (日)。 spec/data/log-retention.md §8 の表と同じ値。 */
export const SIDE_STORE_RETENTION_DAYS = Object.freeze({
  /** 観測: 要約・質問・回答の本文 (最後の受信か回答から)。 */
  cloudObservationBody: 30,
  /** 観測: 画像 (配達から)。 */
  cloudObservationPreview: 7,
  /** 観測: run の行と回答者の Discord ID (最後の受信か回答から)。 本体 DB の配達の対応も同じ。 */
  cloudObservationRun: 180,
  /** AWS: 実行の引数 (解放から)。 */
  cloudAwsInputs: 30,
  /** AWS: 解放を確かめた行 (解放から)。 */
  cloudAwsRun: 180,
  /** Colab: 解放した行 (解放から)。 */
  cloudColabRun: 180,
  /** GLab: 判定した仕様の下書きの本文。 */
  glabDraftBody: 90,
  /** GLab: 人の審査コメント。 */
  glabReviewComment: 30,
  /** GLab: 審査した人の Discord ID。 */
  glabReviewer: 180,
  /** GLab: 下書きの行。 */
  glabDraftRow: 365,
  /** GLab: 期限切れ・失効したトークン。 */
  glabToken: 180,
  /** GLab: 監査のマスク済み IP と国。 */
  glabAuditNetwork: 30,
  /** GLab: 監査の行。 */
  glabAudit: 180,
  /** GLab: 終わった仕様のジョブ。 */
  glabJob: 30,
});

/** 保管庫の置き場。 null は設定が無い (その保管庫は扱わない)。 */
export interface SideStoreLocations {
  /** env `CONCORDIA_ARTIFACT_ROOT` (観測の保管庫のディレクトリ)。 */
  readonly observationRoot: string | null;
  /** AWS の実行の台帳のファイル。 */
  readonly awsJournalPath: string | null;
  /** Colab の実行の台帳のディレクトリ。 */
  readonly colabRoot: string | null;
  /** GLab-UnityHub の保管庫のファイル。 */
  readonly glabDbPath: string | null;
}

/** 本体と同じ置き場の決まり (src/api/register-core.ts の cloudRoot、 src/glab-unity-hub/adapters/hub-config.ts)。 */
export function sideStoreLocations(input: { cloudWorkRoot: string; observationRoot: string | undefined; glabDbPath: string }): SideStoreLocations {
  return {
    observationRoot: input.observationRoot?.trim() ? input.observationRoot : null,
    awsJournalPath: join(input.cloudWorkRoot, "aws", "runs.sqlite"),
    colabRoot: join(input.cloudWorkRoot, "colab"),
    glabDbPath: input.glabDbPath,
  };
}

/** 掃除の 1 周期のために開いた保管庫。 */
export interface OpenedSideStoreSweep {
  readonly name: string;
  readonly steps: readonly RetentionDbStep[];
  /** WAL を切り詰めて閉じる。 */
  finish(): Promise<void>;
}

export interface SideStoreSweepSource {
  readonly name: string;
  /** ファイルが無ければ null (作らない)。 */
  open(): Promise<OpenedSideStoreSweep | null>;
}

const D = SIDE_STORE_RETENTION_DAYS;
const fixed = (days: number) => () => days;

function finisher(db: DbPort): () => Promise<void> {
  return async () => {
    try {
      await truncateSideDbWal(db);
    } finally {
      await db.close();
    }
  };
}

function observationSource(root: string, mainDb: DbQueryable, nowMs: () => number): SideStoreSweepSource {
  return {
    name: "cloud-observation",
    async open() {
      // 受け取りのディレクトリがまだ無い拠点では何もしない (失敗にすると夜の掃除が毎時やり直しになる)。
      if (!(await pathExists(root))) return null;
      const db = await openObservationDb(root, { onlyIfExists: true });
      if (!db) return null;
      const repo = new ObservationRetentionRepo(db);
      const deliveries = new CloudObservationDeliveryMapRepo(mainDb);
      return {
        name: "cloud-observation",
        steps: [
          { name: "cloud-observation-bodies", days: fixed(D.cloudObservationBody), run: (cutoff, limit) => repo.clearBodiesOlderThan(cutoff, limit, nowMs()) },
          { name: "cloud-observation-previews", days: fixed(D.cloudObservationPreview), run: (cutoff, limit) => repo.deleteDeliveredPreviewsOlderThan(cutoff, limit) },
          { name: "cloud-observation-runs", days: fixed(D.cloudObservationRun), run: (cutoff, limit) => repo.deleteRunsOlderThan(cutoff, limit) },
          // run が消えた後の配達の対応 (本体の DB)。 run の手順の後に置く。
          { name: "cloud-observation-delivery-map", days: fixed(D.cloudObservationRun), run: (_cutoff, limit) => deliveries.deleteOrphans((t, a) => repo.hasRun(t, a), limit) },
        ],
        finish: finisher(db),
      };
    },
  };
}

function awsSource(path: string): SideStoreSweepSource {
  return {
    name: "cloud-aws",
    async open() {
      const db = await openAwsJournalDb(path, { onlyIfExists: true });
      if (!db) return null;
      const repo = new AwsJournalRetentionRepo(db);
      return {
        name: "cloud-aws",
        steps: [
          { name: "cloud-aws-inputs", days: fixed(D.cloudAwsInputs), run: (cutoff, limit) => repo.clearInputsReleasedBefore(cutoff, limit) },
          { name: "cloud-aws-runs", days: fixed(D.cloudAwsRun), run: (cutoff, limit) => repo.deleteReleasedBefore(cutoff, limit) },
          // 提案は期限 (15 分) で消す。 cutoff は今 (0 日)。
          { name: "cloud-aws-proposals", days: fixed(0), run: (cutoff, limit) => repo.deleteExpiredProposals(cutoff, limit) },
        ],
        finish: finisher(db),
      };
    },
  };
}

function colabSource(root: string): SideStoreSweepSource {
  return {
    name: "cloud-colab",
    async open() {
      const db = await openColabJournalDb(root, { onlyIfExists: true });
      if (!db) return null;
      const repo = new ColabJournalRetentionRepo(db);
      return {
        name: "cloud-colab",
        steps: [{ name: "cloud-colab-runs", days: fixed(D.cloudColabRun), run: (cutoff, limit) => repo.deleteReleasedBefore(cutoff, limit) }],
        finish: finisher(db),
      };
    },
  };
}

function glabSource(path: string): SideStoreSweepSource {
  return {
    name: "glab-unity-hub",
    async open() {
      const db = await openGlabUnityHubDb(path, { onlyIfExists: true });
      if (!db) return null;
      const repo = new GlabUnityHubRetentionRepo(db);
      return {
        name: "glab-unity-hub",
        steps: [
          { name: "glab-draft-bodies", days: fixed(D.glabDraftBody), run: (cutoff, limit) => repo.clearDecidedDraftBodies(cutoff, limit) },
          { name: "glab-review-comments", days: fixed(D.glabReviewComment), run: (cutoff, limit) => repo.clearReviewComments(cutoff, limit) },
          { name: "glab-reviewers", days: fixed(D.glabReviewer), run: (cutoff, limit) => repo.clearReviewers(cutoff, limit) },
          { name: "glab-drafts", days: fixed(D.glabDraftRow), run: (cutoff, limit) => repo.deleteDrafts(cutoff, limit) },
          { name: "glab-tokens", days: fixed(D.glabToken), run: (cutoff, limit) => repo.deleteEndedTokens(cutoff, limit) },
          { name: "glab-audit-network", days: fixed(D.glabAuditNetwork), run: (cutoff, limit) => repo.clearAuditNetwork(cutoff, limit) },
          { name: "glab-audit", days: fixed(D.glabAudit), run: (cutoff, limit) => repo.deleteAudit(cutoff, limit) },
          { name: "glab-jobs", days: fixed(D.glabJob), run: (cutoff, limit) => repo.deleteFinishedJobs(cutoff, limit) },
        ],
        finish: finisher(db),
      };
    },
  };
}

/** 置き場から、 掃除の対象の保管庫の一覧を作る。 `mainDb` は本体の DB (観測の配達の対応を消す)。 */
export function sideStoreSweepSources(locations: SideStoreLocations, mainDb: DbQueryable, nowMs: () => number): SideStoreSweepSource[] {
  return [
    ...(locations.observationRoot ? [observationSource(locations.observationRoot, mainDb, nowMs)] : []),
    ...(locations.awsJournalPath ? [awsSource(locations.awsJournalPath)] : []),
    ...(locations.colabRoot ? [colabSource(locations.colabRoot)] : []),
    ...(locations.glabDbPath ? [glabSource(locations.glabDbPath)] : []),
  ];
}
