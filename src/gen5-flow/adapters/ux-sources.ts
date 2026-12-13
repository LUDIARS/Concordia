/**
 * プロジェクトの UX 基準のファイルを読む (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-04)。
 *
 * `ux_sources` は登録の本体 checkout からの相対パス (絶対パスも可)。 ディレクトリなら直下の .md を名前順に読む。
 * 読めないものは飛ばす (無ければ「UX 基準なし」と依頼文に書く)。 checkout の外を指す相対パスは読まない。
 */
import { readdir, readFile, stat } from "node:fs/promises";
import { isAbsolute, join, relative, resolve } from "node:path";
import type { Gen5EnabledProject, Gen5UxSource, Gen5UxSourceReader } from "../application/driver-ports.js";

const MAX_FILES = 12;

export class FileGen5UxSources implements Gen5UxSourceReader {
  async read(project: Gen5EnabledProject): Promise<Gen5UxSource[]> {
    const sources: Gen5UxSource[] = [];
    for (const entry of project.config.ux_sources) {
      const path = this.resolve(project.repoPath, entry);
      if (!path) continue;
      for (const file of await this.files(path)) {
        if (sources.length >= MAX_FILES) return sources;
        const text = await readFile(file, "utf8").catch(() => "");
        if (text.trim()) sources.push({ path: project.repoPath ? relative(project.repoPath, file).replaceAll("\\", "/") : file, text });
      }
    }
    return sources;
  }

  private resolve(repoPath: string | null, entry: string): string | null {
    if (isAbsolute(entry)) return entry;
    if (!repoPath) return null;
    const path = resolve(repoPath, entry);
    const rel = relative(repoPath, path);
    return rel.startsWith("..") || isAbsolute(rel) ? null : path;
  }

  private async files(path: string): Promise<string[]> {
    const info = await stat(path).catch(() => null);
    if (!info) return [];
    if (info.isFile()) return [path];
    if (!info.isDirectory()) return [];
    const names = await readdir(path).catch(() => [] as string[]);
    return names.filter((name) => name.endsWith(".md")).sort().map((name) => join(path, name));
  }
}
