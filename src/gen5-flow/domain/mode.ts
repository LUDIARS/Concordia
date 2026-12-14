/**
 * Gen5 の送り手の運用モード (spec/feature/gen5-flow-driver.md「運用モード」)。
 *
 * - `solo` (ソロモード、個人プロダクト): 個人ログインで動かし API を使わない。Calliope は T9a の個人プロダクト
 *   `gen5-calliope` として個人契約の `claude -p`、Conflux はトークンが無ければこの PC の Conflux へトークン無しで送る。
 * - `org` (組織モード): API キー・T9a・トークン前提。Calliope は別アカウント (T3) でだけ動き、無ければ T9a が断る。
 *   Conflux は CONFLUX_URL と CONFLUX_HOOK_TOKEN が必須。
 *
 * 既定は `org` (設定が無いときに今までの経路を変えない)。決定: neco 2026-12-13。
 */
import type { PersonalProductLaunch } from "../../personal-contract/launch-origin.js";

export const GEN5_MODES = ["solo", "org"] as const;
export type Gen5Mode = (typeof GEN5_MODES)[number];

export const GEN5_MODE_ENV = "CONCORDIA_GEN5_MODE";
export const GEN5_DEFAULT_MODE: Gen5Mode = "org";

export function parseGen5Mode(value: string | undefined): Gen5Mode {
  const raw = value?.trim().toLowerCase();
  if (!raw) return GEN5_DEFAULT_MODE;
  if ((GEN5_MODES as readonly string[]).includes(raw)) return raw as Gen5Mode;
  throw new Error(`Invalid ${GEN5_MODE_ENV}: solo か org を指定してください`);
}

/** T9a に名乗る個人プロダクトの名前。組織モードでは名乗らない (別アカウントか、断られるか)。 */
export function gen5CalliopePersonalProduct(mode: Gen5Mode): PersonalProductLaunch | null {
  return mode === "solo" ? "gen5-calliope" : null;
}

/**
 * Actio のタスクを Cc が実装するセッション (ステップ 7、 D21・D28) が T9a に名乗る名前。組織モードでは名乗らない。
 * 個人プロダクトの一覧 (PERSONAL_PRODUCT_LAUNCHES) には neco 2026-12-14 の決定で載っている。
 */
export const GEN5_IMPLEMENT_PERSONAL_PRODUCT = "gen5-implement";
export function gen5ImplementPersonalProduct(mode: Gen5Mode): string | null {
  return mode === "solo" ? GEN5_IMPLEMENT_PERSONAL_PRODUCT : null;
}
