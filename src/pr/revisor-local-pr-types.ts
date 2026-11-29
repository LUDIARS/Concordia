/**
 * Revisor local PR の受け取り型。
 *
 * クライアント (`revisor-client.ts` / `revisor-local-pr-client.ts`) と、 それらが使う
 * 一覧の重ね合わせ・ブランチ検索・リポジトリ別検索の補助が同じ型を共有する。 型を
 * クライアント側に置くと補助 → クライアント → 補助の循環になるので、 ここへ分ける。
 * 公開名はクライアントからも再エクスポートしている。
 */

export interface RevisorRepositoryRegistration {
  repository: string;
  rootPath: string;
  baseRef: string;
}

export interface RevisorLocalPrSummary {
  id: string;
  number: number;
  repository: string;
  headRef: string;
  status: string;
  checkStatus: string;
  headSha?: string;
  baseSha?: string;
  sessionId?: string | null;
  reviewLane?: "standard" | "fast";
  /** 提出時の説明。 GitHub PR 本文へ「審査を通った説明」をそのまま載せるために使う。 */
  title?: string;
  body?: string;
}

/**
 * Revisor の local PR 1 件 (GET /v1/local-prs の pullRequests[])。 Revisor 側は
 * camelCase の JSON をそのまま返すので、 ここでは受け取った形に寄せて型付けする。
 * 未知フィールドは無視する (Revisor の進化で Concordia が落ちないようにする)。
 */
export interface RevisorLocalPr {
  id: string;
  number: number;
  repository: string;
  title: string;
  author: string;
  status: string;
  /** queued | running | test_ok | failed | action_required など。 */
  checkStatus: string;
  draft?: boolean;
  headRef: string;
  baseRef: string;
  headSha: string;
  mergeCommitSha?: string | null;
  reviewedHeadSha?: string | null;
  reviewer?: string | null;
  labels?: string[];
  reasons?: string[];
  advisories?: string[];
  humanQuestion?: string | null;
  createdAt: string;
  updatedAt: string;
  sessionId?: string | null;
  reviewLane?: "standard" | "fast";
}
