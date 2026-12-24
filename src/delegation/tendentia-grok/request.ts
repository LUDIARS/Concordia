/**
 * Tendentia の Grok 委託の受付で確かめること (起動の前と、待ち行列から起こす直前の両方で使う)。
 *
 * - ひな形は DB にあり画面から書き換えられるので、無人の起動では、コードの定義と同じときだけ動かす。
 * - 保存先は Cc が書くので、`cwd` の中の、まだ無い `.json` に限る。
 *
 * @implements spec/feature/tendentia-grok-delegation.md
 */

import { lstat, realpath, stat } from "node:fs/promises";
import { basename, dirname, isAbsolute, join, relative, sep } from "node:path";
import type { InputSchemaItem } from "../../db/delegation-repo.js";
import { TENDENTIA_GROK_PRODUCT } from "../../personal-contract/tendentia-grok.js";
import type { DelegationDefinition, InvokeInput } from "../contracts.js";
import { TENDENTIA_GROK_TEMPLATES } from "./templates.js";

/** 文字の入力の上限 (話題の言葉・日時・予測の要約に足りる長さ)。 */
const TEXT_MAX = 2_000;
const COUNT_MAX = 50;
// 改行を含む制御文字は、指示の見出しをまねる入力になるので受けない。
const CONTROL_RE = /[\u0000-\u001f\u007f\u2028\u2029]/u;

export type ResultPathCheck = { ok: true; path: string } | { ok: false; error: string };

function sameSchema(stored: string, expected: readonly InputSchemaItem[]): boolean {
  try {
    const rows = JSON.parse(stored) as InputSchemaItem[];
    return Array.isArray(rows) && rows.length === expected.length && rows.every((row, i) =>
      row.name === expected[i]!.name && row.type === expected[i]!.type && Boolean(row.required) === Boolean(expected[i]!.required)
      && row.default === undefined);
  } catch {
    return false;
  }
}

function emptyOptions(json: string | null | undefined): boolean {
  if (!json?.trim()) return true;
  try {
    const value = JSON.parse(json) as unknown;
    return value === null || (typeof value === "object" && !Array.isArray(value) && Object.keys(value as object).length === 0);
  } catch {
    return false;
  }
}

/** 登録済みの定義が、コードの定義と同じか (本文・AI・モデルの役割・入力・設定・場所)。 */
export function matchesShippedDefinition(def: DelegationDefinition): boolean {
  const shipped = TENDENTIA_GROK_TEMPLATES.find((template) => template.call_name === def.call_name);
  return Boolean(shipped)
    && def.target_provider === shipped!.target_provider
    && def.model === shipped!.model
    && def.prompt_template === shipped!.prompt_template
    && sameSchema(def.input_schema, shipped!.input_schema ?? [])
    && emptyOptions(def.runtime_options_json)
    && !def.default_cwd?.trim();
}

function argumentProblem(def: DelegationDefinition, args: Record<string, unknown>): string | null {
  const shipped = TENDENTIA_GROK_TEMPLATES.find((template) => template.call_name === def.call_name);
  const known = new Set((shipped?.input_schema ?? []).map((item) => item.name));
  for (const [name, value] of Object.entries(args)) {
    if (!known.has(name)) return `unknown_arg:${name}`;
    if (typeof value === "string" && (value.length > TEXT_MAX || CONTROL_RE.test(value))) return `invalid_arg:${name}`;
    if (typeof value === "number" && !(Number.isInteger(value) && value >= 1 && value <= COUNT_MAX)) return `invalid_arg:${name}`;
  }
  return null;
}

/** 保存先が `cwd` の中の、まだ無い `.json` か。親フォルダの実体で比べるので、リンクで外へ出る形も断る。 */
export async function checkResultPath(cwd: string | null | undefined, savePath: unknown): Promise<ResultPathCheck> {
  if (typeof cwd !== "string" || !isAbsolute(cwd)) return { ok: false, error: "tendentia_cwd_required" };
  if (typeof savePath !== "string" || !isAbsolute(savePath) || !/^[^<>:"|?*]+\.json$/i.test(basename(savePath))) {
    return { ok: false, error: "tendentia_save_path_invalid" };
  }
  let root: string;
  let parent: string;
  try {
    root = await realpath(cwd);
    parent = await realpath(dirname(savePath));
    if (!(await stat(parent)).isDirectory()) return { ok: false, error: "tendentia_save_path_invalid" };
  } catch {
    return { ok: false, error: "tendentia_save_path_unavailable" };
  }
  const inside = relative(root, parent);
  if (inside === ".." || inside.startsWith(`..${sep}`) || isAbsolute(inside)) return { ok: false, error: "tendentia_save_path_outside_cwd" };
  const path = join(parent, basename(savePath));
  try {
    await lstat(path);
    return { ok: false, error: "tendentia_save_path_exists" };
  } catch (error) {
    return (error as NodeJS.ErrnoException).code === "ENOENT" ? { ok: true, path } : { ok: false, error: "tendentia_save_path_unavailable" };
  }
}

/** 起動してよい委託か。だめなら理由を返す。 */
export async function tendentiaGrokProblem(def: DelegationDefinition, input: InvokeInput): Promise<string | null> {
  if (def.target_provider !== "grok" || (input.overrides?.provider ?? "grok") !== "grok") return "tendentia_grok_provider_required";
  if (input.personal_product === TENDENTIA_GROK_PRODUCT && !matchesShippedDefinition(def)) return "tendentia_template_modified";
  const argument = argumentProblem(def, input.args ?? {});
  if (argument) return `tendentia_${argument}`;
  const result = await checkResultPath(input.cwd, input.args?.save_path);
  return result.ok ? null : result.error;
}
