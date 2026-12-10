/**
 * 凍結した Postgres の baseline のファイル (src/db/postgres/baselines/*.ts) の中身を作る (spec/design/db-port.md §15.7)。
 * 道具 (tools/generate-postgres-baselines.mjs) が書き、 テストが今の SQLite の台帳から作った中身と比べる。
 *
 * SRP: 文の並びを TypeScript のファイルの文字にすることだけ。
 */

import type { BaselineTargetName } from "./baseline-targets.js";

const FILE_NAMES: Record<BaselineTargetName, string> = {
  concordia: "concordia",
  cloud_observation: "cloud-observation",
  cloud_aws: "cloud-aws",
  cloud_colab: "cloud-colab",
  glab_unity_hub: "glab-unity-hub",
};

/** リポジトリの根からの相対パス。 */
export function baselineModulePath(target: BaselineTargetName): string {
  return `src/db/postgres/baselines/${FILE_NAMES[target]}.ts`;
}

/** 書き出す定数の名前。 */
export function baselineConstantName(target: BaselineTargetName): string {
  return `${target.toUpperCase()}_POSTGRES_BASELINE`;
}

function templateLiteral(statement: string): string {
  return "`" + statement.replace(/\\/g, "\\\\").replace(/`/g, "\\`").replace(/\$\{/g, "\\${") + "`";
}

export function baselineModuleSource(target: BaselineTargetName, statements: readonly string[]): string {
  return [
    "// 自動で作ったファイル。 手で書き換えない (tools/generate-postgres-baselines.mjs、 spec/design/db-port.md §15.7)。",
    `// 元: ${target === "concordia" ? "本体の DB" : `別の保管庫 ${target}`} の SQLite の台帳の最新のスキーマ。`,
    "",
    `export const ${baselineConstantName(target)}: readonly string[] = Object.freeze([`,
    ...statements.map((statement) => `  ${templateLiteral(statement)},`),
    "]);",
    "",
  ].join("\n");
}
