/**
 * Calliope のスキルを 1 回きりの文章生成で走らせる (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-04)。
 *
 * 起動の前に T9a (spec/feature/personal-contract-auto-stop.md) を通す。 Gen5 の送り手は連鎖で動くので起点は `self-automation`。
 * 名乗る個人プロダクトは運用モードで決まる (domain/mode.ts):
 * - ソロモード: `gen5-calliope` を名乗り、 T9a が `personal` を返すので個人契約 (CLI ログイン) の `claude -p` で走らせる
 *   (adapters/calliope-personal-one-shot.ts)。 API キーは使わない。
 * - 組織モード: 名乗らない。 T9a は別アカウント (T3) のキーがあれば `separate-account` (runAvailableText)、 無ければ `refused`。
 * `refused` なら起動せず、 呼び手 (ジョブ) は保留にして後で再試行する。 個人ログインへは落とさない。
 */
import {
  decidePersonalContractRoute, type LaunchOrigin, type PersonalProductLaunch,
} from "../../personal-contract/launch-origin.js";
import {
  buildGen5CalliopePrompt, parseGen5CalliopeOutput, type Gen5CalliopeSkillName,
} from "../domain/calliope-skills.js";
import type { Gen5Calliope, Gen5CalliopeResult } from "./driver-ports.js";

/** Gen5 の送り手の起点 (T9a)。 */
export const GEN5_DRIVER_LAUNCH_ORIGIN: LaunchOrigin = "self-automation";

/** T9a の個人プロダクトとしての名前 (personal-contract/launch-origin.ts の PERSONAL_PRODUCT_LAUNCHES)。 */
export const GEN5_CALLIOPE_PERSONAL_PRODUCT: PersonalProductLaunch = "gen5-calliope";

type Write = (prompt: string) => Promise<{ ok: true; text: string } | { ok: false; error: string }>;

export interface Gen5CalliopeRunnerDeps {
  /** T9a に名乗る個人プロダクトの名前 (ソロモードは gen5-calliope、組織モードは null。domain/mode.ts)。 */
  personalProduct: PersonalProductLaunch | null;
  /** ワンショットの別アカウント (T3) で動かせるか。 */
  separateAccountReady: () => boolean;
  /** スキルの本文を名前で読む。 */
  skillBody: (name: Gen5CalliopeSkillName) => Promise<string>;
  /** 1 回きりの文章生成 (ツール無し、 別アカウント固定、 T3)。 T9a が separate-account のとき使う。 */
  write: Write;
  /** 1 回きりの文章生成 (ツール無し、 個人契約の CLI ログイン)。 T9a が personal のとき使う。 */
  writePersonal: Write;
}

export class Gen5CalliopeRunner implements Gen5Calliope {
  constructor(private readonly deps: Gen5CalliopeRunnerDeps) {}

  async run<N extends Gen5CalliopeSkillName>(
    name: N, materials: ReadonlyArray<{ heading: string; body: string }>,
  ): Promise<Gen5CalliopeResult<N>> {
    const route = decidePersonalContractRoute({
      origin: GEN5_DRIVER_LAUNCH_ORIGIN, separateAccountRoute: this.deps.separateAccountReady(),
      personalProduct: this.deps.personalProduct,
    });
    if (route.route === "refused") return { ok: false, kind: "refused", reason: route.reason };
    const prompt = buildGen5CalliopePrompt(await this.deps.skillBody(name), materials);
    const written = route.route === "personal" ? await this.deps.writePersonal(prompt) : await this.deps.write(prompt);
    if (!written.ok) return { ok: false, kind: "unavailable", reason: written.error };
    const parsed = parseGen5CalliopeOutput(name, written.text);
    return parsed.ok ? { ok: true, value: parsed.value } : { ok: false, kind: "invalid", reason: parsed.reason };
  }
}
