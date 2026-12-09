import { inWriteTransaction, queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";
import { normalizeRepoOrigin } from "../pr/normalize.js";
import { seedDomainReview } from "./domain-review-seed.js";
import { recordProjectCodeRename, renamedFromByCode, type ProjectCodeRename } from "./project-code-renames.js";

export interface ProjectCodeRow {
  code: string;
  project: string;
  repo_path: string;
  repo_origin: string | null;
  /** ドメインレビュー (Discord へのドメイン情報投稿) の対象か。 0 / 1。 */
  domain_review: number;
  ddd_enabled?: number;
  contract_enabled?: number;
  tests_required?: number;
  ontime_tests_required?: number;
  conflux_flow?: number;
  deploy_notify?: string;
  /** デプロイ通知の明示設定 (JSON)。 NULL は未設定で、現行の配送規則を使う。 */
  deploy_notification?: string | null;
  /** リリース通知の明示設定 (JSON)。 NULL は未設定。 デプロイの設定とは独立。 */
  release_notification?: string | null;
  /** Revisor registry workflow の最後に確認できた値。null は未登録または未確認。 */
  revisor_workflow?: "revisor" | "github" | null;
  /**
   * GitHub Issue ワークフロー (Cc ラベル起点の修正 → PR) の opt-in。
   * 既定 0 — 登録しただけの repository では発火しない。
   * @implements spec/feature/github-issue-workflow.md — 契約
   */
  github_issue_workflow: number;
  /**
   * パブリックイシュー (Actio の認証なしの公開面) に出してよいか。 0 / 1、 既定 0。
   * @implements SPEC-BOUNTY-PUBLIC
   */
  public_issues?: number;
  added_by: string;
  created_at: number;
  updated_at: number;
}

export interface ProjectCodeRegistration {
  code: string;
  project: string;
  repoPath: string;
  repoOrigin: string | null;
  addedBy: string;
}

export class ProjectCodeConflictError extends Error {
  constructor(readonly field: "code" | "project" | "repo_path" | "repo_origin") {
    super(`project code registration conflicts on ${field}`);
    this.name = "ProjectCodeConflictError";
  }
}

/**
 * Cc 所有の project-code registry。初期 seed は持たず、明示登録だけを保存する。
 *
 * 読み取りは同期のまま呼ばれる (Discord・Slack・session の判定、forum の解決など 30 か所を超える)。
 * そのため表の写しを持ち、読み取りは写しから返す (spec/design/db-port.md §9)。
 * - 写しは `ready` で読む。起動の流れは `ready` を待ってから使う。
 * - 自分の書き込みはコミットの後に読み直すので、書いた直後から新しい値を返す。
 * - 別のプロセスの書き込みは `startRefresh` の間隔で読み直して拾う (書くのは core の API だけ)。
 * 衝突の検査は写しではなく、書き込みのトランザクションの中で DB を読んで決める。
 */
export class ProjectCodesRepo {
  private rows: ProjectCodeRow[] = [];
  private renames: ProjectCodeRename[] = [];
  /** 読み直しの順番。後から始めた読み直しの結果を、先に始めた遅い読み直しで上書きしない。 */
  private refreshSeq = 0;
  private appliedSeq = 0;
  readonly ready: Promise<void>;

  constructor(private readonly db: DbQueryable) {
    this.ready = this.refresh();
    // 待つ側 (起動の流れ) には失敗のまま届く。待たずに作っただけの所で未処理の拒否にしない。
    this.ready.catch(() => undefined);
  }

  /** 表を読み直して写しを入れ替える。 */
  async refresh(): Promise<void> {
    const seq = ++this.refreshSeq;
    const rows = await this.db.query<ProjectCodeRow>("SELECT * FROM project_codes ORDER BY code COLLATE BINARY");
    const renames = await this.db.query<ProjectCodeRename>("SELECT from_code, to_code, renamed_at FROM project_code_renames ORDER BY id");
    if (seq < this.appliedSeq) return;
    this.appliedSeq = seq;
    this.rows = rows;
    this.renames = renames;
  }

  /** 別のプロセスの書き込みを拾うための定期の読み直し。前の回が終わっていなければ次の回を飛ばす。 */
  startRefresh(intervalMs = 15_000, warn: (message: string) => void = () => undefined): () => void {
    let running = false;
    const timer = setInterval(() => {
      if (running) return;
      running = true;
      void this.refresh()
        .catch((error: unknown) => warn(`project codes could not be refreshed: ${String(error)}`))
        .finally(() => { running = false; });
    }, intervalMs);
    timer.unref();
    return () => clearInterval(timer);
  }

  list(): ProjectCodeRow[] {
    return [...this.rows];
  }

  /**
   * @implements spec/feature/local-pr-merge-authorization.md — project_codes lookup
   *
   * repo_origin (owner/repo) から登録を引く。 local PR のマージ認可が
   * 「その repository が Cc の管理下にあるか」を確かめるために使う
   * (spec/feature/local-pr-merge-authorization.md)。
   *
   * 保存値は `https://github.com/LUDIARS/Concordia.git` と `LUDIARS/Concordia` の
   * どちらの表記もありうるので、 突き合わせは PR 側と同じ normalizeRepoOrigin で
   * 揃えてから大小文字を畳む。 表記差を「別プロジェクト」と誤判定すると、 直したい
   * ときに限ってマージできない、 という置き換え前と同じ不安定さに戻る。
   */
  findByRepoOrigin(repoOrigin: string): ProjectCodeRow | null {
    const target = normalizeRepoOrigin(repoOrigin).toLowerCase();
    if (!target) return null;
    return this.rows.find(
      (row) => normalizeRepoOrigin(row.repo_origin ?? "").toLowerCase() === target,
    ) ?? null;
  }

  /** 登録中の code ごとの旧 code (新しい順)。改名の無い code は含まない。 */
  renamedFrom(): Map<string, string[]> {
    return renamedFromByCode(this.renames, new Set(this.rows.map((row) => row.code)));
  }

  findByCode(code: string): ProjectCodeRow | null {
    return this.rows.find((row) => row.code === code) ?? null;
  }

  /**
   * 検査と INSERT は 1 transaction に閉じる。 別々の statement のままだと、 同時に走った
   * 2 つの登録が両方 assertUnclaimed を通過し、 片方が UNIQUE 制約の生エラー (= API 500) に
   * なる。 transaction 内なら後発は必ず ProjectCodeConflictError として返る。
   */
  async register(input: ProjectCodeRegistration): Promise<{ row: ProjectCodeRow; created: boolean }> {
    // repo_path の UNIQUE は COLLATE NOCASE、 つまり大小文字しか畳まない。 `E:\...` と
    // `E:/...` は SQLite から見ると別文字列なので、 生のまま入れると同じ repository が
    // 別 code で二重登録できてしまう。 区切りだけ正規化してから保存し、 DB の制約が
    // そのまま「1 repository = 1 code」を保証するようにする。
    // 小文字化はしない — repo_path は spawn の cwd と表示にそのまま使う実パス。
    const repoPath = canonicalSeparators(input.repoPath);
    const result = await inWriteTransaction(this.db, async (tx) => {
      const existing = await readByCode(tx, input.code);
      if (existing) {
        if (sameRegistration(existing, input)) return { row: existing, created: false };
        throw new ProjectCodeConflictError("code");
      }
      await assertUnclaimed(tx, "project", input.project);
      await assertUnclaimed(tx, "repo_path", repoPath);
      if (input.repoOrigin) await assertUnclaimed(tx, "repo_origin", input.repoOrigin);

      const now = Date.now();
      // 新規登録も migration と同じ規則で初期値を入れる。 さもないと
      // 列追加後に登録された LUDIARS プロダクトだけが OFF で取り残される。
      const domainReview = seedDomainReview({ project: input.project, repoOrigin: input.repoOrigin }) ? 1 : 0;
      await tx.exec(`
        INSERT INTO project_codes(
          code, project, repo_path, repo_origin, domain_review, added_by, created_at, updated_at
        )
        VALUES (?, ?, ?, ?, ?, ?, ?, ?)
      `, [input.code, input.project, repoPath, input.repoOrigin, domainReview, input.addedBy, now, now]);
      return { row: (await readByCode(tx, input.code))!, created: true };
    });
    await this.refresh();
    return result;
  }

  /**
   * 登録済み行の部分更新。 code の付け替え (rename) も受ける。 検査と UPDATE は
   * register と同じく 1 transaction に閉じ、 衝突は ProjectCodeConflictError で返す。
   */
  async update(code: string, patch: {
    code?: string;
    project?: string;
    repoPath?: string;
    repoOrigin?: string | null;
    domainReview?: boolean;
    dddEnabled?: boolean;
    contractEnabled?: boolean;
    testsRequired?: boolean;
    ontimeTestsRequired?: boolean;
    confluxFlow?: boolean;
    deployNotify?: string;
    deployNotification?: string;
    releaseNotification?: string;
  }): Promise<ProjectCodeRow | null> {
    const updated = await inWriteTransaction(this.db, async (tx) => {
      const existing = await readByCode(tx, code);
      if (!existing) return null;
      const nextCode = patch.code ?? existing.code;
      const nextProject = patch.project ?? existing.project;
      const nextRepoPath = patch.repoPath === undefined
        ? existing.repo_path
        : canonicalSeparators(patch.repoPath);
      const nextRepoOrigin = patch.repoOrigin === undefined ? existing.repo_origin : patch.repoOrigin;
      const nextDomainReview = patch.domainReview === undefined
        ? existing.domain_review
        : (patch.domainReview ? 1 : 0);

      if (nextCode !== existing.code && await readByCode(tx, nextCode)) {
        throw new ProjectCodeConflictError("code");
      }
      await assertUnclaimed(tx, "project", nextProject, existing.code);
      await assertUnclaimed(tx, "repo_path", nextRepoPath, existing.code);
      if (nextRepoOrigin) await assertUnclaimed(tx, "repo_origin", nextRepoOrigin, existing.code);

      await tx.exec(`
        UPDATE project_codes
        SET code = ?, project = ?, repo_path = ?, repo_origin = ?, domain_review = ?, ddd_enabled = ?, contract_enabled = ?, tests_required = ?, ontime_tests_required = ?, conflux_flow = ?, deploy_notify = ?, deploy_notification = ?, release_notification = ?, updated_at = ?
        WHERE code = ? COLLATE BINARY
      `, [
        nextCode, nextProject, nextRepoPath, nextRepoOrigin, nextDomainReview,
        patch.dddEnabled === undefined ? existing.ddd_enabled ?? 0 : Number(patch.dddEnabled),
        patch.contractEnabled === undefined ? existing.contract_enabled ?? 0 : Number(patch.contractEnabled),
        patch.testsRequired === undefined ? existing.tests_required ?? 0 : Number(patch.testsRequired),
        patch.ontimeTestsRequired === undefined ? existing.ontime_tests_required ?? 0 : Number(patch.ontimeTestsRequired),
        patch.confluxFlow === undefined ? existing.conflux_flow ?? 0 : Number(patch.confluxFlow),
        patch.deployNotify === undefined ? existing.deploy_notify ?? "[]" : patch.deployNotify,
        patch.deployNotification === undefined ? existing.deploy_notification ?? null : patch.deployNotification,
        patch.releaseNotification === undefined ? existing.release_notification ?? null : patch.releaseNotification,
        Date.now(), existing.code,
      ]);
      // 改名は同じ transaction で履歴に残す (Actio が旧 code のタスクを付け替える根拠)。
      await recordProjectCodeRename(tx, existing.code, nextCode, Date.now());
      return readByCode(tx, nextCode);
    });
    if (updated) await this.refresh();
    return updated;
  }

  /** GitHub Issue ワークフローの opt-in を切り替える。 @implements spec/feature/github-issue-workflow.md */
  async setGithubIssueWorkflow(code: string, enabled: boolean): Promise<ProjectCodeRow | null> {
    return this.updateColumn("UPDATE project_codes SET github_issue_workflow = ?, updated_at = ? WHERE code = ? COLLATE BINARY", [enabled ? 1 : 0, Date.now(), code], code);
  }

  async setRevisorWorkflow(code: string, workflow: "revisor" | "github" | null): Promise<ProjectCodeRow | null> {
    return this.updateColumn("UPDATE project_codes SET revisor_workflow = ?, updated_at = ? WHERE code = ? COLLATE BINARY", [workflow, Date.now(), code], code);
  }

  /**
   * パブリックイシューに出してよいかを切り替える (spec/feature/bug-bounty.md §8)。
   * @implements SPEC-BOUNTY-PUBLIC
   */
  async setPublicIssues(code: string, enabled: boolean): Promise<ProjectCodeRow | null> {
    return this.updateColumn("UPDATE project_codes SET public_issues = ?, updated_at = ? WHERE code = ? COLLATE BINARY", [enabled ? 1 : 0, Date.now(), code], code);
  }

  /** パブリックイシューに出してよいプロジェクト。 @implements SPEC-BOUNTY-PUBLIC */
  listPublicIssues(): ProjectCodeRow[] {
    return this.rows.filter((row) => Number(row.public_issues ?? 0) === 1);
  }

  /** opt-in 済みだけを返す (ポーリングの対象集合)。 */
  listGithubIssueWorkflow(): ProjectCodeRow[] {
    return this.rows.filter((row) => Number(row.github_issue_workflow) === 1);
  }

  async remove(code: string): Promise<boolean> {
    const removed = (await this.db.exec("DELETE FROM project_codes WHERE code = ? COLLATE BINARY", [code])).changes > 0;
    if (removed) await this.refresh();
    return removed;
  }

  /**
   * 作業ディレクトリから登録を引く。 セッションの cwd は worktree
   * (`<root>/Concordia-feat-x`) であることが多いので、 完全一致 → 配下 →
   * 「同じ親ディレクトリで basename が `<project>-` で始まる」 の順に緩めて探す。
   * どれにも当たらなければ null (呼び出し側は「不明」として扱う)。
   */
  findByRepoPath(repoPath: string): ProjectCodeRow | null {
    const target = normalizePath(repoPath ?? "");
    if (!target) return null;
    const rows = this.rows;
    const exact = rows.find((row) => normalizePath(row.repo_path) === target);
    if (exact) return exact;
    const inside = rows.find((row) => target.startsWith(`${normalizePath(row.repo_path)}/`));
    if (inside) return inside;
    const parent = target.slice(0, target.lastIndexOf("/"));
    const base = target.slice(target.lastIndexOf("/") + 1);
    return rows.find((row) => {
      const rowPath = normalizePath(row.repo_path);
      const rowParent = rowPath.slice(0, rowPath.lastIndexOf("/"));
      const rowBase = rowPath.slice(rowPath.lastIndexOf("/") + 1);
      return rowParent === parent && rowBase !== "" && base.startsWith(`${rowBase}-`);
    }) ?? null;
  }

  /**
   * `project_codes.domain_review` (ドメインレビューの opt-in、 設計 §8.2 C-3)。
   *
   * 列は別 PR で入る。 **列がまだ無い / 登録が引けない場合は null** を返し、
   * 呼び出し側は「判定できない = 止めない」として扱う — マージ順に依存させないため。
   * 写しは `SELECT *` で読むので、列が無ければ行にその鍵が無い。
   */
  domainReviewFor(repoPath: string): boolean | null {
    const row = this.findByRepoPath(repoPath) as (ProjectCodeRow & { domain_review?: unknown }) | null;
    if (!row || !("domain_review" in row)) return null;
    if (row.domain_review === null || row.domain_review === undefined) return null;
    return Number(row.domain_review) !== 0;
  }

  private async updateColumn(sql: string, params: Array<string | number | null>, code: string): Promise<ProjectCodeRow | null> {
    const info = await this.db.exec(sql, params);
    if (info.changes === 0) return null;
    await this.refresh();
    return this.findByCode(code);
  }
}

async function readByCode(db: DbQueryable, code: string): Promise<ProjectCodeRow | null> {
  return queryOne<ProjectCodeRow>(db, "SELECT * FROM project_codes WHERE code = ? COLLATE BINARY", [code]);
}

async function assertUnclaimed(
  db: DbQueryable,
  field: "project" | "repo_path" | "repo_origin",
  value: string,
  excludeCode?: string,
): Promise<void> {
  // field は閉じた union のみ。 値は常に bind parameter で渡す。
  const found = await queryOne<{ code: string }>(
    db,
    `SELECT code FROM project_codes WHERE ${field} = ? COLLATE NOCASE `
    + `AND code != ? COLLATE BINARY LIMIT 1`,
    [value, excludeCode ?? ""],
  );
  if (found) throw new ProjectCodeConflictError(field);
}

function sameRegistration(row: ProjectCodeRow, input: ProjectCodeRegistration): boolean {
  return row.project.toLowerCase() === input.project.toLowerCase()
    && normalizePath(row.repo_path) === normalizePath(input.repoPath)
    && normalizeOptional(row.repo_origin) === normalizeOptional(input.repoOrigin);
}

/** 区切りと末尾スラッシュだけ揃える。 大小文字は DB の COLLATE NOCASE に任せる。 */
function canonicalSeparators(value: string): string {
  return value.replace(/\\/g, "/").replace(/\/+$/, "");
}

function normalizePath(value: string): string {
  return canonicalSeparators(value).toLowerCase();
}

function normalizeOptional(value: string | null): string {
  return value?.trim().toLowerCase() ?? "";
}
