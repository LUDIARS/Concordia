/**
 * 別の保管庫の Postgres の台帳 (spec/design/db-port.md §12.2・§15.7)。 保管庫ごとに別スキーマ (side-stores.ts の
 * `postgresSchema`) に置き、 台帳もスキーマごとに持つ。 SQLite の台帳とは別に、 版 1 の baseline から数える。
 *
 * SQLite の台帳に版を足したら、 ここにも同じ変更の版を足す (baseline は書き直さない)。
 *
 * SRP: 保管庫ごとの Postgres の台帳の並びだけ。
 */

import type { PortMigration } from "../port-migrator.js";
import { sqlMigration } from "../side-store/sql-migration.js";
import type { SideStoreName } from "../side-store/side-stores.js";
import { CLOUD_AWS_POSTGRES_BASELINE } from "./baselines/cloud-aws.js";
import { CLOUD_COLAB_POSTGRES_BASELINE } from "./baselines/cloud-colab.js";
import { CLOUD_OBSERVATION_POSTGRES_BASELINE } from "./baselines/cloud-observation.js";
import { GLAB_UNITY_HUB_POSTGRES_BASELINE } from "./baselines/glab-unity-hub.js";

const baseline = (name: string, statements: readonly string[]): PortMigration =>
  sqlMigration({ version: 1, name: `${name}-baseline`, statements });

export const SIDE_STORE_POSTGRES_MIGRATIONS: Readonly<Record<SideStoreName, readonly PortMigration[]>> = Object.freeze({
  cloud_observation: Object.freeze([baseline("cloud-observation", CLOUD_OBSERVATION_POSTGRES_BASELINE)]),
  cloud_aws: Object.freeze([baseline("cloud-aws", CLOUD_AWS_POSTGRES_BASELINE)]),
  cloud_colab: Object.freeze([baseline("cloud-colab", CLOUD_COLAB_POSTGRES_BASELINE)]),
  glab_unity_hub: Object.freeze([baseline("glab-unity-hub", GLAB_UNITY_HUB_POSTGRES_BASELINE)]),
});
