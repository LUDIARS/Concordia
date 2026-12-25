/**
 * チームの登録先と本社プロジェクトを突き合わせるための、リポジトリの鍵と行の形。
 *
 * team-project-policy.ts (判断) と team-project-policy.contract.ts (契約) の両方が読む。
 * 契約が判断のファイルから直接読むと、判断 → 契約 → 判断の輪になるのでここに置く。
 */
import { isOwnerRepo, normalizeRepoOrigin } from "../pr/normalize.js";

export interface TeamDeskProject {
  code: string;
  repoOrigin: string | null;
  repoPath: string;
}

export function teamRepositoryKey(origin: string): string | null {
  const value = origin.trim().replace(/^ssh:\/\/git@github\.com\//i, "git@github.com:");
  if (!isOwnerRepo(value) && !/^(?:https:\/\/github\.com\/|git@github\.com:)/i.test(value)) return null;
  const normalized = normalizeRepoOrigin(value);
  return isOwnerRepo(normalized) ? normalized.toLowerCase() : null;
}
