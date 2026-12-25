/**
 * Gen5 ループを回すプロジェクトの設定 `CONCORDIA_GEN5_PROJECTS` (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-01)。
 *
 * 未設定・空は「どのプロジェクトも無効」。 値が壊れていれば起動時に投げる (黙って無効にしない)。
 * 純関数: env を読むのは呼び手 (runtime)。
 */
import { posix, win32 } from "node:path";
import { z } from "zod";

const projectCode = z.string().regex(/^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$/);
const text = z.string().trim().min(1).max(500);

/** 設定は Windows の本番と Linux の検査の両方で読む。 動かしている OS に依らず、 どちらの書き方の絶対パスも受ける。 */
function isAbsolute(value: string): boolean {
  return posix.isAbsolute(value) || win32.isAbsolute(value);
}

const Replay = z.object({
  command: text,
  args: z.array(z.string().max(2_000)).max(64).default([]),
  cwd: z.string().min(1).refine(isAbsolute, "cwd は絶対パス"),
  /** 既定 120 分 (ICE の autoplay-run は内部で 90 分の上限を持つので、 それより長く待つ)。 */
  timeout_minutes: z.number().int().min(1).max(24 * 60).default(120),
}).strict();

const Project = z.object({
  conflux_project: projectCode,
  /** Praeforma のプロジェクト ID (仕様の同期先。 ステップ 3→4 で同期的に使うので必須)。 */
  praeforma_project: z.string().min(1).max(64),
  ux_sources: z.array(z.string().min(1).max(500)).max(20).default([]),
  actio_assignee: z.string().min(1).max(200).nullable().default(null),
  replay: Replay.nullable().default(null),
}).strict();

const Projects = z.record(projectCode, Project);

export type Gen5ProjectConfig = z.infer<typeof Project>;
export type Gen5ReplayConfig = z.infer<typeof Replay>;
export type Gen5ProjectsConfig = Readonly<Record<string, Gen5ProjectConfig>>;

export const GEN5_PROJECTS_ENV = "CONCORDIA_GEN5_PROJECTS";

export function parseGen5ProjectsConfig(value: string | undefined): Gen5ProjectsConfig {
  const raw = value?.trim();
  if (!raw) return {};
  let json: unknown;
  try {
    json = JSON.parse(raw);
  } catch {
    throw new Error(`Invalid ${GEN5_PROJECTS_ENV}: JSON として読めません`);
  }
  const parsed = Projects.safeParse(json);
  if (!parsed.success) {
    const issue = parsed.error.issues[0];
    throw new Error(`Invalid ${GEN5_PROJECTS_ENV}: ${issue?.path.join(".") || "(全体)"} ${issue?.message ?? ""}`.trim());
  }
  return parsed.data;
}
