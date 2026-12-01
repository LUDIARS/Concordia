/**
 * `/consult` のモーダル送信から技術レベルを決める (spec/feature/tech-consultation.md §3.2)。
 *
 * 本人が書いた値が先で、 無ければ公開ページからの判定、 依頼者メモの順。 公開ページを読むのは
 * 時間がかかるので、 読む前に Discord への応答を保留させる。
 *
 * @implements SPEC-CONSULT-SKILL-SOURCE
 */

import type { RequesterProfileRow } from "../db/requester-profiles-repo.js";
import type { ConsultIntake, ConsultIntakeDefaults } from "../dialogue/intake.js";
import { extractProfileUrls, type ProfileUrls } from "../dialogue/profile-urls.js";

export interface ConsultSkillDeps {
  /** 依頼者メモの既定値 (保存済みの級・判定の級・公開 URL)。 */
  defaults(userId: string): ConsultIntakeDefaults | null;
  /** 渡した URL を登録し、 判定が無ければ読んで判定する。 級が無ければ null (例外は投げない)。 */
  assess(userId: string, urls: ProfileUrls): Promise<string | null>;
}

/** 依頼者メモ 1 行を受付の既定値へ読む。 */
export function consultDefaultsOf(profile: RequesterProfileRow | null): ConsultIntakeDefaults | null {
  if (!profile) return null;
  return {
    skill_level: profile.skill_level,
    role_title: profile.role_title,
    assessed_level: profile.assessed_level,
    profile_url: [profile.github_url, profile.portfolio_url].filter(Boolean).join(" "),
  };
}

/** 今回の相談で使う技術レベル。 決まらなければ空文字。 */
export async function consultModalSkillLevel(input: {
  typed: string;
  profileUrl: string;
  userId: string;
  skill?: ConsultSkillDeps;
  /** 公開ページを読む前に 1 回呼ぶ (応答の保留)。 */
  beforeReading(): Promise<void>;
}): Promise<string> {
  const { typed, skill, userId } = input;
  if (!skill) return typed;
  const urls = extractProfileUrls(input.profileUrl, { unlabelled: true }).urls;
  const defaults = skill.defaults(userId);
  const stored = extractProfileUrls(defaults?.profile_url ?? "", { unlabelled: true }).urls;
  const newPage = (["github", "portfolio"] as const).some((kind) => urls[kind] && urls[kind] !== stored[kind]);
  // 既定値のまま新しい URL を足した人は、 その URL からの判断を求めている。
  const prefilled = defaults?.assessed_level || defaults?.skill_level || "";
  if (typed && !(newPage && typed === prefilled)) {
    if (urls.github || urls.portfolio) void skill.assess(userId, urls);
    return typed;
  }
  await input.beforeReading();
  return await skill.assess(userId, urls) || typed || defaults?.skill_level?.trim() || "";
}

/** 級が決まらなかったときの本人への返事。 書いた内容を添える (モーダルの入力は他に残らない)。 */
export function consultSkillUnreadableMessage(intake: ConsultIntake): string {
  return [
    "技術レベルを判定できませんでした。「技術レベル」に 初級・中級・上級 か経験年数を書いて、もう一度 `/consult` を実行してください。",
    "",
    `知りたいこと: ${intake.topic}`,
    ...(intake.purpose ? [`目的: ${intake.purpose}`] : []),
  ].join("\n").slice(0, 2_000);
}
