/**
 * GitHub の公開情報からの判定材料 (spec/feature/tech-consultation.md §3.2)。
 */
import { describe, expect, it, vi } from "vitest";
import { readGitHubPublicMaterial } from "./github-public-material.js";

function api(files: Array<{ filename: string; patch?: string }>) {
  return vi.fn(async (path: string): Promise<unknown> => {
    if (path.startsWith("/users/")) return [{ name: "game", language: "C#", fork: false }];
    if (path.startsWith("/search/commits")) {
      return { items: [
        { sha: "m", commit: { message: "Merge branch 'x'" }, repository: { full_name: "team/jam" } },
        { sha: "a", commit: { message: "ランキングを追加\n詳細" }, repository: { full_name: "someone/game" } },
      ] };
    }
    return { files };
  });
}

describe("readGitHubPublicMaterial", () => {
  it("本人が作者の commit の差分を読み、 生成物と取り込んだコードは読まない", async () => {
    const json = api([
      { filename: "Assets/Scripts/Ranking.cs", patch: "+class Ranking {}" },
      { filename: "Assets/Plugins/Borrowed.cs", patch: "+class Borrowed {}" },
      { filename: "Assets/Scene.unity", patch: "+generated" },
    ]);
    const material = await readGitHubPublicMaterial("someone", json);
    expect(material).toContain("class Ranking");
    expect(material).toContain("ランキングを追加");
    expect(material).not.toContain("Borrowed");
    expect(material).not.toContain("generated");
    expect(json.mock.calls.map(([path]) => path)).toContain("/repos/someone/game/commits/a");
    expect(json.mock.calls.map(([path]) => path)).not.toContain("/repos/team/jam/commits/m");
  });

  it("本人のコードが読めなければ材料にしない", async () => {
    expect(await readGitHubPublicMaterial("someone", api([{ filename: "image.png" }]))).toBeNull();
  });

  it("公開 API の失敗は呼び出し元へ返す", async () => {
    await expect(readGitHubPublicMaterial("someone", async () => { throw new Error("github_public_api_403"); }))
      .rejects.toThrow("github_public_api_403");
  });
});
