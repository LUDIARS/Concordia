/**
 * 利用枠 (使用率・リセット時刻・プラン) を取る正当な経路が今は無い provider。
 *
 * 2026-12-06 (別アカウント方針レビュー C1): Claude の利用枠は Claude Code の資格情報ファイルを読んで
 * 内部用の使用量 API から取っていた。 その経路を撤去したので、 過去にその経路で集めて
 * cost_limit_samples に残った値 (個人契約のプラン・使用率・リセット時刻) も表示や API に出さない。
 * 別アカウントの API 応答から取る経路ができたら、 ここから外す。
 */
export const UNSOURCED_LIMIT_PROVIDERS: readonly string[] = ["claude-code"];

const unsourced = new Set(UNSOURCED_LIMIT_PROVIDERS);

export function isUnsourcedLimitProvider(provider: string): boolean {
  return unsourced.has(provider);
}

/** 保存済みの利用枠サンプルから、 取得経路の無い provider の行を除く。 */
export function withoutUnsourcedLimitSamples<T extends { provider: string }>(rows: readonly T[]): T[] {
  return rows.filter((row) => !unsourced.has(row.provider));
}
