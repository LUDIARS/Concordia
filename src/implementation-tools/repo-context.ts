import { execFile } from "node:child_process";
import { readFile, realpath } from "node:fs/promises";
import { dirname, isAbsolute, join, relative, resolve, sep } from "node:path";
import { promisify } from "node:util";
import { ImplementationBindFailure } from "./bind-failure.js";

const execFileAsync = promisify(execFile);
const GIT_TIMEOUT_MS = 5_000;

export interface ImplementationRepoContext {
  repoPath: string;
  repoOrigin: string | null;
  branch: string;
}

export type WorkspaceCheckoutScope = "workspace" | "workspace-root" | "root-worktree" | "outside";

function isWithinPath(candidate: string, root: string): boolean {
  const rel = relative(root, candidate);
  return rel !== ".." && !rel.startsWith(`..${sep}`) && !isAbsolute(rel);
}

/** True when a real path remains under one of the configured workspace roots. */
export async function isWithinWorkspace(path: string, workspaceRoots: readonly string[]): Promise<boolean> {
  const candidate = await realpath(path).catch(() => null);
  if (!candidate) return false;
  for (const root of workspaceRoots) {
    const workspaceRoot = await realpath(root).catch(() => null);
    if (!workspaceRoot) continue;
    if (isWithinPath(candidate, workspaceRoot)) return true;
  }
  return false;
}

/** An external checkout must be linked in both directions to a workspace root's Git directory. */
export async function classifyWorkspaceCheckout(
  cwd: string, repoPath: string, workspaceRoots: readonly string[],
): Promise<WorkspaceCheckoutScope> {
  const canonical = (path: string) => realpath(path).catch(() => null);
  const [candidate, checkout, ...roots] = await Promise.all([cwd, repoPath, ...workspaceRoots].map(canonical));
  if (!candidate || !checkout || !isWithinPath(candidate, checkout)) return "outside";
  if (roots.some(root => root && relative(root, checkout) === "")) return "workspace-root";
  if (roots.some(root => root && isWithinPath(checkout, root))) return "workspace";
  if (!roots.some(Boolean)) return "outside";

  try {
    const dirs = await git(checkout, ["rev-parse", "--path-format=absolute", "--git-common-dir", "--git-dir"]);
    const [commonPath, adminPath] = dirs.split(/\r?\n/);
    if (!commonPath || !adminPath) return "outside";
    const [common, admin] = await Promise.all([canonical(commonPath), canonical(adminPath)]);
    if (!common || !admin || relative(join(common, "worktrees"), dirname(admin)) !== ""
      || !roots.some(root => root && relative(join(root, ".git"), common) === "")) return "outside";

    // A copied .git marker can point at another checkout's administrative directory.
    const backlink = (await readFile(join(admin, "gitdir"), "utf8")).trim();
    const marker = backlink && await canonical(resolve(admin, backlink));
    return marker && relative(join(checkout, ".git"), marker) === "" ? "root-worktree" : "outside";
  } catch {
    // Missing or unreadable Git metadata grants no exception to workspace containment.
    return "outside";
  }
}

async function git(cwd: string, args: readonly string[]): Promise<string> {
  try {
    const result = await execFileAsync("git", ["-C", cwd, ...args], {
    windowsHide: true,
    timeout: GIT_TIMEOUT_MS,
    maxBuffer: 64 * 1024,
    encoding: "utf8",
    });
    return result.stdout.trim();
  } catch (error) {
    const failure = error as NodeJS.ErrnoException & { killed?: boolean; stderr?: string };
    // config --get exits 1 only when the optional origin setting is absent.
    if (args[0] === "config" && String(failure.code) === "1") return "";
    const reason = failure.code === "ENOENT" ? "git_unavailable"
      : failure.killed ? "git_timeout"
      : /dubious ownership/i.test(failure.stderr ?? "") ? "git_ownership"
      : /not a git repository/i.test(failure.stderr ?? "") ? "git_not_repository" : "git_failed";
    throw new ImplementationBindFailure("repository", reason, error);
  }
}

export async function inspectImplementationRepo(cwd: string,
  runGit: (cwd: string, args: readonly string[]) => Promise<string> = git): Promise<ImplementationRepoContext> {
  const requested = cwd.trim();
  if (!requested || !isAbsolute(requested)) throw new ImplementationBindFailure("repository", "invalid_cwd");
  const repoPath = resolve(await runGit(requested, ["rev-parse", "--show-toplevel"]));
  const [branch, repoOrigin] = await Promise.all([
    runGit(repoPath, ["branch", "--show-current"]),
    runGit(repoPath, ["config", "--get", "remote.origin.url"]),
  ]);
  if (!branch) throw new ImplementationBindFailure("repository", "unnamed_branch");
  return { repoPath, repoOrigin: repoOrigin || null, branch };
}
