/**
 * 登録プロジェクトと CONCORDIA_GEN5_PROJECTS を合わせて、 Gen5 が有効なプロジェクトを引く
 * (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-01)。
 * 送信元の綴りは既存の規則 (resolvePlaytestProjectCode、 CC-GEN5-STATUS-03) で登録コードへ寄せる。 新しい正規化は足さない。
 */
import { resolvePlaytestProjectCode } from "../../playtest-review/project-code.js";
import type { Gen5ProjectsConfig } from "../domain/project-config.js";
import type { Gen5EnabledProject, Gen5ProjectDirectory } from "../application/driver-ports.js";

interface ProjectRow {
  code: string;
  project: string;
  repo_path: string | null;
}

export interface RegisteredProjects {
  list(): ProjectRow[];
  findByRepoOrigin(origin: string): ProjectRow | null;
}

export class RegisteredGen5Projects implements Gen5ProjectDirectory {
  constructor(private readonly registered: RegisteredProjects, private readonly config: Gen5ProjectsConfig) {}

  byCode(raw: string): Gen5EnabledProject | null {
    const rows = this.registered.list();
    const code = resolvePlaytestProjectCode(raw, rows);
    return this.enabled(rows.find((row) => row.code === code) ?? null);
  }

  byRepository(repository: string): Gen5EnabledProject | null {
    return this.enabled(this.registered.findByRepoOrigin(repository));
  }

  private enabled(row: ProjectRow | null): Gen5EnabledProject | null {
    if (!row || !Object.hasOwn(this.config, row.code)) return null;
    return { code: row.code, name: row.project, repoPath: row.repo_path, config: this.config[row.code]! };
  }
}
