/**
 * 論理 runtime (本社 / 子会社) が持つチームの写し。
 *
 * チームの会社 (teams.subsidiary_id) は作成後に変わらないので、 一度「自社のチーム」と分かった id は
 * 写しに残してよい。 Discord の同期の振り分け (メッセージの受付・議論の配信の担当判定) は写しを読み、
 * イベント処理のように await できる所は `ownsNow` で DB を読み直す (読み直した結果は写しへ反映する)。
 * 写しが新しいチームを知るまでの遅れは `refresh` の間隔まで (spec/design/db-port.md §10)。
 */
export interface TeamOwnershipSource {
  find(teamId: string): Promise<{ id: string; subsidiary_id: string | null } | null>;
  listForSubsidiary(subsidiaryId: string | null): Promise<readonly { id: string }[]>;
}

export interface TeamOwnershipSnapshot {
  /** 写しで判定する (同期)。 */
  owns(teamId: string | null | undefined): boolean;
  /** DB を読んで判定し、 写しを更新する。 */
  ownsNow(teamId: string | null | undefined): Promise<boolean>;
  /** 自社のチームを読み直して写しを入れ替える。 */
  refresh(): Promise<void>;
}

export function createTeamOwnershipSnapshot(
  source: TeamOwnershipSource,
  subsidiaryId: string | null,
): TeamOwnershipSnapshot {
  let owned = new Set<string>();
  return {
    owns(teamId) {
      return Boolean(teamId) && owned.has(teamId as string);
    },
    async ownsNow(teamId) {
      if (!teamId) return false;
      const team = await source.find(teamId);
      const mine = team !== null && (team.subsidiary_id ?? null) === subsidiaryId;
      if (mine) owned.add(teamId);
      else owned.delete(teamId);
      return mine;
    },
    async refresh() {
      const teams = await source.listForSubsidiary(subsidiaryId);
      owned = new Set(teams.map(team => team.id));
    },
  };
}
