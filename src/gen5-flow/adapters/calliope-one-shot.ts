/**
 * Calliope のスキルの本文の読み取りと、 1 回きりの文章生成 (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-04)。
 *
 * 文章生成は既存の runAvailableText (ツール無し、 別アカウントのキーで動く T3。 GUH-CALLIOPE と同じ口)。
 * 別アカウントで動かせるかは、 その runAvailableText が選ぶ実行先 (separateAccountTextModel) があるかで決める。
 * 無ければ T9a が断る (application/calliope-runner.ts)。 個人ログインへは落とさない。
 */
import { readFile } from "node:fs/promises";
import { fileURLToPath } from "node:url";
import type { OneShotTier } from "@ludiars/one-shot";
import type { ClaudeRunResult } from "../../rules/claude-runner.js";
import { separateAccountTextModel, type SeparateAccountKeyPresence } from "../../rules/separate-account-text-model.js";
import { GEN5_CALLIOPE_SKILLS, type Gen5CalliopeSkillName } from "../domain/calliope-skills.js";

/** スキルの段で使う生成の格 (振り分けは判断の質が要るので high)。 */
export const GEN5_CALLIOPE_TIER: OneShotTier = "high";
const TIMEOUT_MS = 180_000;
const ERROR_MAX = 300;

/** リポジトリの根 (src/gen5-flow/adapters と dist/gen5-flow/adapters のどちらからも 3 つ上)。 */
const REPO_ROOT = new URL("../../../", import.meta.url);

export async function readGen5CalliopeSkill(name: Gen5CalliopeSkillName, root: URL = REPO_ROOT): Promise<string> {
  return readFile(fileURLToPath(new URL(GEN5_CALLIOPE_SKILLS[name].file, root)), "utf8");
}

export function gen5SeparateAccountReady(keys: () => SeparateAccountKeyPresence, tier: OneShotTier = GEN5_CALLIOPE_TIER): boolean {
  return separateAccountTextModel({ tier, keys: keys() }) !== null;
}

type RunText = (prompt: string, options: { tier?: OneShotTier; timeoutMs?: number }) => Promise<ClaudeRunResult>;

export function gen5OneShotWriter(runText: RunText, tier: OneShotTier = GEN5_CALLIOPE_TIER) {
  return async (prompt: string): Promise<{ ok: true; text: string } | { ok: false; error: string }> => {
    const result = await runText(prompt, { tier, timeoutMs: TIMEOUT_MS });
    if (result.ok) return { ok: true, text: result.stdout };
    return { ok: false, error: (result.stderr || "one_shot_failed").slice(0, ERROR_MAX) };
  };
}
