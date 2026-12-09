/**
 * SQL の文の並びで書く migration (別の保管庫の台帳。 side-db.ts)。
 *
 * 指紋 (checksum) は版・名前・文の並びから作る (本体の台帳と同じ `migrationChecksum`)。 当てた後に文を書き換えると
 * 次に開いたときに止まるので、 当てた migration は凍結し、 変えるときは新しい版を足す。
 *
 * SRP: 文の並びを口の上の migration にするだけ。
 */

import { migrationChecksum } from "../migration-plan.js";
import type { PortMigration } from "../port-migrator.js";
import type { DbTransaction } from "../port/types.js";

export interface SqlMigrationSpec {
  readonly version: number;
  readonly name: string;
  readonly statements: readonly string[];
  /** 文の前に確かめること (当ててよい状態か)。 指紋には入らない。 */
  readonly precheck?: (tx: DbTransaction) => Promise<void>;
}

export function sqlMigration(spec: SqlMigrationSpec): PortMigration {
  const source = spec.statements.join(";\n");
  return {
    version: spec.version,
    name: spec.name,
    checksum: migrationChecksum({ version: spec.version, name: spec.name, source }),
    async up(tx) {
      if (spec.precheck) await spec.precheck(tx);
      for (const statement of spec.statements) await tx.exec(statement);
    },
  };
}
