/**
 * 試遊感想の gameId を Cc の登録プロジェクトコードへ揃える (spec/feature/playtest-review-notify.md — 変更列)。
 *
 * Ingenium の gameId はゲームの置き場の名前 (例 `ice`) で、 Cc の登録コード (例 `ICE`) と大小が違うことがある。
 * 任務の対象プロジェクトは登録コードで照合する (大小を区別する) ので、 そのままでは変更列のイベントが任務から見えない。
 * プロジェクトコードは大小で別物になりうる (`Mn` と `MN`) ため、 大小を無視した一致は「1 件に決まるとき」だけ採る。
 */
export interface ProjectCodeCandidate {
  code: string;
  project: string;
}

/**
 * 1. 登録コードと完全一致すればそのまま。
 * 2. コードかプロジェクト名が大小を無視して一致する登録がちょうど 1 件なら、 その登録コード。
 * 3. それ以外 (無い・複数) は gameId のまま (推測で別のプロジェクトへ寄せない)。
 */
export function resolvePlaytestProjectCode(gameId: string, registered: readonly ProjectCodeCandidate[]): string {
  if (registered.some((row) => row.code === gameId)) return gameId;
  const folded = gameId.toLowerCase();
  const codes = new Set(
    registered
      .filter((row) => row.code.toLowerCase() === folded || row.project.toLowerCase() === folded)
      .map((row) => row.code),
  );
  return codes.size === 1 ? [...codes][0] : gameId;
}
