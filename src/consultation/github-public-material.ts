/**
 * 相談者の GitHub の公開情報を、 技術レベル判定の材料にする (spec/feature/tech-consultation.md §3.2)。
 *
 * ログインしない公開 API だけを使い、 本人が作者の commit の差分と公開リポジトリの一覧を読む。
 * 接続先は api.github.com に固定し、 転送は追わない。 読んだ内容は返すだけで残さない。
 *
 * @implements SPEC-CONSULT-SKILL-SOURCE
 */

import { z } from "zod";

const API_ORIGIN = "https://api.github.com";
const REQUEST_TIMEOUT_MS = 10_000;
const MAX_RESPONSE_CHARS = 2_000_000;
const MAX_COMMITS = 8;
const MAX_FILE_CHARS = 2_000;
export const MAX_GITHUB_MATERIAL_CHARS = 14_000;

const SOURCE_FILE = /\.(?:cs|cpp|cc|c|h|hpp|ts|tsx|js|jsx|mjs|py|java|kt|go|rs|swift|lua|gd|shader|hlsl|glsl|php|rb|vue|svelte|html|css|sql)$/i;
/** 生成物と取り込んだ外部コードは本人の力の材料にしない。 */
const BORROWED_PATH = /(?:^|\/)(?:node_modules|vendor|third[_-]?party|packages|library|plugins|assetstore|textmesh pro|external|dist|build|generated)\/|\.(?:min\.(?:js|css)|designer\.cs|g\.cs|generated\.[a-z]+)$/i;

export type GitHubJson = (path: string) => Promise<unknown>;

const Repos = z.array(z.object({ name: z.string(), language: z.string().nullable(), fork: z.boolean() }));
const Search = z.object({
  items: z.array(z.object({
    sha: z.string(),
    commit: z.object({ message: z.string() }),
    repository: z.object({ full_name: z.string() }),
  })),
});
const Commit = z.object({
  files: z.array(z.object({ filename: z.string(), patch: z.string().optional() })).default([]),
});

export const requestGitHubJson: GitHubJson = async (path) => {
  const response = await fetch(`${API_ORIGIN}${path}`, {
    headers: { accept: "application/vnd.github+json", "user-agent": "concordia" },
    redirect: "error",
    signal: AbortSignal.timeout(REQUEST_TIMEOUT_MS),
  });
  if (!response.ok) throw new Error(`github_public_api_${response.status}`);
  const text = await response.text();
  if (text.length > MAX_RESPONSE_CHARS) throw new Error("github_public_api_too_large");
  return JSON.parse(text) as unknown;
};

/** 本人の公開コードが 1 つも読めなければ null (判定の材料にしない)。 API の失敗は投げる。 */
export async function readGitHubPublicMaterial(user: string, json: GitHubJson = requestGitHubJson): Promise<string | null> {
  const name = encodeURIComponent(user);
  const repos = Repos.parse(await json(`/users/${name}/repos?type=owner&sort=pushed&per_page=15`));
  const found = Search.parse(await json(`/search/commits?q=author%3A${name}&sort=author-date&order=desc&per_page=40`));
  const excerpts: string[] = [];
  let length = 0;
  for (const commit of spreadByRepository(found.items.filter((item) => !/^Merge /.test(item.commit.message)))) {
    if (length >= MAX_GITHUB_MATERIAL_CHARS) break;
    const [owner, repo] = commit.repository.full_name.split("/");
    if (!owner || !repo) continue;
    let detail: z.infer<typeof Commit>;
    try {
      detail = Commit.parse(await json(
        `/repos/${encodeURIComponent(owner)}/${encodeURIComponent(repo)}/commits/${encodeURIComponent(commit.sha)}`,
      ));
    } catch {
      // 消えた・大きすぎる commit は飛ばし、 読めた分で判定する。
      continue;
    }
    for (const file of detail.files) {
      if (length >= MAX_GITHUB_MATERIAL_CHARS) break;
      if (!file.patch || !SOURCE_FILE.test(file.filename) || BORROWED_PATH.test(file.filename)) continue;
      const excerpt = `### ${commit.repository.full_name} ${file.filename}\n`
        + `commit: ${commit.commit.message.split("\n")[0]!.slice(0, 120)}\n${file.patch.slice(0, MAX_FILE_CHARS)}`;
      excerpts.push(excerpt);
      length += excerpt.length;
    }
  }
  if (excerpts.length === 0) return null;
  const list = repos.map((repo) => `- ${repo.name} (${repo.language ?? "言語不明"}${repo.fork ? "、 fork" : ""})`);
  return [
    "## 公開リポジトリ", ...list, "", "## 本人が作者の commit の差分 (抜粋)", ...excerpts,
  ].join("\n").slice(0, MAX_GITHUB_MATERIAL_CHARS);
}

/** 1 つのリポジトリに偏らないよう、 リポジトリを順に回って新しい commit から選ぶ。 */
function spreadByRepository<T extends { repository: { full_name: string } }>(items: readonly T[]): T[] {
  const groups = new Map<string, T[]>();
  for (const item of items) {
    const group = groups.get(item.repository.full_name) ?? [];
    group.push(item);
    groups.set(item.repository.full_name, group);
  }
  const picked: T[] = [];
  for (let round = 0; picked.length < MAX_COMMITS; round++) {
    const row = [...groups.values()].flatMap((group) => group[round] ?? []);
    if (row.length === 0) break;
    picked.push(...row.slice(0, MAX_COMMITS - picked.length));
  }
  return picked;
}
