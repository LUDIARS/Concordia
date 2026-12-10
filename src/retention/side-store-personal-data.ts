/**
 * 本体の DB とは別の保管庫の、 人単位の書き出しと削除 (`/v1/privacy`、 spec/data/log-retention.md §8.6)。
 *
 * | platform | 保管庫 | 書き出し | 削除 |
 * | --- | --- | --- | --- |
 * | discord | 観測 (`cloud_observation_answers`) | 質問と回答の本文・時刻 | 回答の本文を空、 回答者を `redacted` |
 * | discord | GLab のトークン (`glab_unity_tokens`) | 識別子・ラベル・時刻 (ハッシュは出さない) | 行を消す (接続中の WS は次の要求で切れる) |
 * | discord | GLab の監査 (`glab_unity_audit`) | 時刻・種類・操作・結果・国・マスク済み IP | 人を `redacted`、 IP・国・詳細を NULL |
 * | discord | GLab の下書き (`glab_unity_spec_drafts`) | 審査した下書きと審査コメント | 審査した人と審査コメントを NULL |
 * | cernere | AWS の実行 (`cloud_aws_runs`) | 実行の識別子・時刻 | 解放を確かめた行の依頼者を `redacted`。 動いている行は残す (`retained`) |
 * | cernere | Colab の実行 (`cloud_colab_runs`) | 同上 | 同上 |
 *
 * AWS と Colab の依頼者は Web の SSO (Cernere) の user ID で持つので、 platform `cernere` で引く。
 * 保管庫のファイルが無ければ 0 件。 開けなかった保管庫は `incomplete` に挙げる (本体の削除は済んでいる)。
 *
 * SRP: 保管庫を開いて repo を呼び、 結果をまとめるだけ。 SQL は各保管庫の repo。
 */

import { openObservationDb } from "../cloud-observation/observation-db.js";
import { ObservationPersonalDataRepo } from "../cloud-observation/personal-data-repo.js";
import { openAwsJournalDb } from "../cloud-work/aws-journal-db.js";
import { AwsJournalRetentionRepo } from "../cloud-work/aws-journal-retention.js";
import { openColabJournalDb } from "../cloud-work/colab-journal-db.js";
import { ColabJournalRetentionRepo } from "../cloud-work/colab-journal-retention.js";
import { pathExists } from "../db/side-store/path-exists.js";
import { truncateSideDbWal } from "../db/side-store/side-db.js";
import type { DbPort } from "../db/port/types.js";
import { openGlabUnityHubDb } from "../glab-unity-hub/adapters/hub-db.js";
import { GlabUnityHubRetentionRepo } from "../glab-unity-hub/adapters/retention-repo.js";
import { SIDE_STORE_RETENTION_DAYS, type SideStoreLocations } from "./side-store-retention.js";

export type SidePersonPlatform = "discord" | "cernere";

export const SIDE_PERSON_STORES = Object.freeze({
  discord: ["cloud_observation_answers", "glab_unity_tokens", "glab_unity_audit", "glab_unity_spec_drafts"],
  cernere: ["cloud_aws_runs", "cloud_colab_runs"],
} as const);

/** Cernere の user ID (UUID など)。 SQL へは値として渡すだけ (LIKE には使わない)。 */
const CERNERE_USER_ID = /^[A-Za-z0-9._:-]{1,128}$/;

export function isCernereUserId(value: string): boolean {
  return CERNERE_USER_ID.test(value);
}

export interface SideRetainedItem {
  store: string;
  kept: string;
  reason_kind: string;
  /** 消える日が決まっていない (解放を待つ) ものは null。 */
  expires_at: string | null;
}

export interface SidePersonExport {
  stores: Record<string, Array<Record<string, unknown>>>;
  incomplete: string[];
}

export interface SidePersonErase {
  counts: Record<string, number>;
  retained: SideRetainedItem[];
  incomplete: string[];
}

export interface SideStorePersonalData {
  exportPerson(platform: SidePersonPlatform, userId: string): Promise<SidePersonExport>;
  erasePerson(platform: SidePersonPlatform, userId: string): Promise<SidePersonErase>;
}

interface Store<E, R> {
  readonly names: readonly string[];
  open(): Promise<DbPort | null>;
  exportRows(db: DbPort, userId: string): Promise<E>;
  erase(db: DbPort, userId: string): Promise<R>;
}

/** 開いて使って閉じる。 開けなかった・失敗したら null (incomplete に挙げる)。 書いたら WAL を切り詰める。 */
async function withStore<T>(open: () => Promise<DbPort | null>, use: (db: DbPort) => Promise<T>, wrote: boolean): Promise<{ value: T | null; failed: boolean }> {
  let db: DbPort | null;
  try {
    db = await open();
  } catch {
    return { value: null, failed: true };
  }
  if (!db) return { value: null, failed: false };
  try {
    const value = await use(db);
    if (wrote) await truncateSideDbWal(db).catch(() => undefined);
    return { value, failed: false };
  } catch {
    return { value: null, failed: true };
  } finally {
    await db.close();
  }
}

const unreleased = (store: string, kept: number): SideRetainedItem => ({
  store,
  kept: `動いている実行の行 ${kept} 件 (依頼者の ID を含む)。 未解放の行を消すと二重の投入になるので、 解放を確かめるまで残す。`
    + ` 解放の後にもう一度削除するか、 解放から ${SIDE_STORE_RETENTION_DAYS.cloudAwsRun} 日で消える。`,
  reason_kind: "unreleased_cloud_run",
  expires_at: null,
});

export function createSideStorePersonalData(locations: SideStoreLocations): SideStorePersonalData {
  const observation: Store<Record<string, Array<Record<string, unknown>>>, Record<string, number>> | null = locations.observationRoot
    ? {
      names: ["cloud_observation_answers"],
      open: async () => ((await pathExists(locations.observationRoot!)) ? openObservationDb(locations.observationRoot!, { onlyIfExists: true }) : null),
      exportRows: async (db, userId) => ({
        cloud_observation_answers: (await new ObservationPersonalDataRepo(db).exportAnswers(userId)) as unknown as Array<Record<string, unknown>>,
      }),
      erase: async (db, userId) => ({ cloud_observation_answers: await new ObservationPersonalDataRepo(db).eraseAnswers(userId) }),
    }
    : null;
  const glab: Store<Record<string, Array<Record<string, unknown>>>, Record<string, number>> | null = locations.glabDbPath
    ? {
      names: ["glab_unity_tokens", "glab_unity_audit", "glab_unity_spec_drafts"],
      open: () => openGlabUnityHubDb(locations.glabDbPath!, { onlyIfExists: true }),
      exportRows: (db, userId) => new GlabUnityHubRetentionRepo(db).exportPerson(userId),
      erase: (db, userId) => new GlabUnityHubRetentionRepo(db).erasePerson(userId),
    }
    : null;
  const aws: Store<Record<string, Array<Record<string, unknown>>>, { erased: number; kept: number }> | null = locations.awsJournalPath
    ? {
      names: ["cloud_aws_runs"],
      open: () => openAwsJournalDb(locations.awsJournalPath!, { onlyIfExists: true }),
      exportRows: async (db, userId) => ({
        cloud_aws_runs: (await new AwsJournalRetentionRepo(db).exportOwner(userId)) as unknown as Array<Record<string, unknown>>,
      }),
      erase: (db, userId) => new AwsJournalRetentionRepo(db).eraseOwner(userId),
    }
    : null;
  const colab: Store<Record<string, Array<Record<string, unknown>>>, { erased: number; kept: number }> | null = locations.colabRoot
    ? {
      names: ["cloud_colab_runs"],
      open: () => openColabJournalDb(locations.colabRoot!, { onlyIfExists: true }),
      exportRows: async (db, userId) => ({
        cloud_colab_runs: (await new ColabJournalRetentionRepo(db).exportOwner(userId)) as unknown as Array<Record<string, unknown>>,
      }),
      erase: (db, userId) => new ColabJournalRetentionRepo(db).eraseOwner(userId),
    }
    : null;

  const discordStores = [observation, glab];
  const ownerStores = [aws, colab];

  return {
    async exportPerson(platform, userId) {
      const stores: Record<string, Array<Record<string, unknown>>> = Object.fromEntries(SIDE_PERSON_STORES[platform].map((name) => [name, []]));
      const incomplete: string[] = [];
      for (const store of platform === "discord" ? discordStores : ownerStores) {
        if (!store) continue;
        const { value, failed } = await withStore(store.open, (db) => store.exportRows(db, userId), false);
        if (failed) incomplete.push(...store.names);
        if (value) Object.assign(stores, value);
      }
      return { stores, incomplete };
    },

    async erasePerson(platform, userId) {
      const counts: Record<string, number> = Object.fromEntries(SIDE_PERSON_STORES[platform].map((name) => [name, 0]));
      const retained: SideRetainedItem[] = [];
      const incomplete: string[] = [];
      if (platform === "discord") {
        for (const store of discordStores) {
          if (!store) continue;
          const { value, failed } = await withStore(store.open, (db) => store.erase(db, userId), true);
          if (failed) incomplete.push(...store.names);
          if (value) Object.assign(counts, value);
        }
      } else {
        for (const store of ownerStores) {
          if (!store) continue;
          const name = store.names[0]!;
          const { value, failed } = await withStore(store.open, (db) => store.erase(db, userId), true);
          if (failed) incomplete.push(name);
          if (!value) continue;
          counts[name] = value.erased;
          if (value.kept > 0) retained.push(unreleased(name, value.kept));
        }
      }
      return { counts, retained, incomplete };
    },
  };
}
