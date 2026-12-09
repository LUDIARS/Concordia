/**
 * 本体の DB とは別に持つ保管庫 (SQLite のファイル) の一覧 (正本)。
 *
 * Postgres へ移すとき (移行の C-7) は、 同じ Postgres の別スキーマへ置く (移行の設計 D13)。 `postgresSchema` が
 * そのスキーマの名前で、 口を開く側は保管庫の名前 (`name`) だけを渡す。 資格情報の渡し先 (`processes`) と
 * 写しの道具 (C-10) の対象もこの一覧から作る。 置き場が本体の作業ディレクトリの外にあるもの
 * (`outsideWorkingDirectory`) と、 本体ではない別のサービスが書くものを取りこぼさないため。
 *
 * spec: spec/design/db-port.md §12、 spec/data/log-retention.md §8。
 *
 * SRP: 一覧だけ (純粋なデータ)。 開き方は side-db.ts、 掃除は src/retention/side-store-retention.ts。
 */

export type SideStoreName = "cloud_observation" | "cloud_aws" | "cloud_colab" | "glab_unity_hub";

export interface SideStoreDefinition {
  readonly name: SideStoreName;
  /** 今のファイル名。 */
  readonly file: string;
  /** 置き場の決まり (env か、 本体の DB のパスからの相対)。 */
  readonly location: string;
  /** 本体の作業ディレクトリの外にあるか (夜の VACUUM・WAL の見張りの範囲外)。 */
  readonly outsideWorkingDirectory: boolean;
  /** 開くプロセス (Excubitor の code)。 書くプロセスには Postgres の書き込みの資格情報が要る。 */
  readonly processes: ReadonlyArray<{ readonly code: string; readonly access: "write" | "read"; readonly use: string }>;
  /** Postgres へ移すときのスキーマ名。 */
  readonly postgresSchema: string;
}

export const SIDE_STORES: readonly SideStoreDefinition[] = Object.freeze([
  {
    name: "cloud_observation",
    file: "observations.sqlite",
    location: "env CONCORDIA_ARTIFACT_ROOT の直下",
    outsideWorkingDirectory: true,
    processes: [
      { code: "concordia-cloud-artifact", access: "write", use: "クラウドからの観測の受信 (別サービス)" },
      { code: "concordia", access: "write", use: "Discord のフォーラムへの配達と回答 (本体か chat-worker)、 Cloud Work の status (読むだけ)、 掃除、 人単位の削除" },
    ],
    postgresSchema: "cc_cloud_observation",
  },
  {
    name: "cloud_aws",
    file: "runs.sqlite",
    location: "dirname(CONCORDIA_DB_PATH)/cloud-work/aws",
    outsideWorkingDirectory: false,
    processes: [{ code: "concordia", access: "write", use: "AWS の実行 (定時の受け持ちがあるとき)、 掃除、 人単位の削除" }],
    postgresSchema: "cc_cloud_aws",
  },
  {
    name: "cloud_colab",
    file: "colab-runs.sqlite",
    location: "dirname(CONCORDIA_DB_PATH)/cloud-work/colab",
    outsideWorkingDirectory: false,
    processes: [{ code: "concordia", access: "write", use: "Colab の実行 (定時の受け持ちがあるとき)、 掃除、 人単位の削除" }],
    postgresSchema: "cc_cloud_colab",
  },
  {
    name: "glab_unity_hub",
    file: "glab-unity-hub.sqlite",
    location: "env GLAB_UNITY_HUB_DB_PATH、 無ければ dirname(CONCORDIA_DB_PATH)",
    outsideWorkingDirectory: false,
    processes: [
      { code: "concordia-glab-unity-hub", access: "write", use: "トークンの照合・監査・カリオペ・仕様の下書き (別プロセス)" },
      { code: "concordia", access: "write", use: "Discord の /glab-unity-token、 GitHub の webhook (ジョブを積む)、 掃除、 人単位の削除" },
    ],
    postgresSchema: "cc_glab_unity_hub",
  },
]);

export function sideStoreDefinition(name: SideStoreName): SideStoreDefinition {
  const definition = SIDE_STORES.find((store) => store.name === name);
  if (!definition) throw new TypeError(`unknown side store: ${String(name)}`);
  return definition;
}
