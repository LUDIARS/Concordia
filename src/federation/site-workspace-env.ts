/**
 * 拠点の作業場所の許可リストの adapter (env を読み、 実在するディレクトリへ解決する)。
 *
 * 許可リストは env だけで決める (`CONCORDIA_OWNER_*` と同じ扱い。 反映は再起動)。 本社・設定画面・
 * AI セッションからは変えられない。 キーだけの項目は拠点の作業ルート (拠点のローカル設定) の直下を探し、
 * シンボリックリンクで作業ルートの外へ出るものは許さない。
 *
 * 解決は起動時に 1 回だけ行って実体のパスを固定する (`pinSiteWorkspaces`)。 起動後に設定 API で作業ルートを
 * 差し替えても、 許可リストの場所は変わらない。 ドライブ直下・ルート・ホーム・UNC は使わない。
 *
 * @implements spec/feature/federation-link.md §作業場所の許可リスト (SPEC-FED-SITE-WORKSPACES)
 */
import { realpath, stat } from "node:fs/promises";
import { isAbsolute, relative, resolve as resolvePath, sep } from "node:path";
import {
  isUnsafeSiteWorkspacePath,
  parseSiteWorkspaceAllowlist,
  selectSiteWorkspace,
  siteWorkspaceRefusal,
  type SiteWorkspaceAllowlist,
  type SiteWorkspaceEntry,
} from "./site-workspace-allowlist.js";

export const SITE_WORKSPACES_ENV = "CONCORDIA_FEDERATION_ALLOWED_WORKSPACES";

export type SiteWorkspaceResolution =
  | { ok: true; key: string; /** 実体のパス (シンボリックリンクを解いた後)。 spawn-session には project ではなく cwd で渡す。 */ cwd: string }
  | { ok: false; error: string };

export type SiteWorkspaceResolver = (requestedKey: string | undefined) => Promise<SiteWorkspaceResolution>;

/** 起動時に固定した許可リスト (キー → 実体のパス)。 解決できなかった項目は持たない。 */
export interface PinnedSiteWorkspaces {
  allowlist: SiteWorkspaceAllowlist;
  paths: ReadonlyMap<string, string>;
}

type Log = { warn: (message: string) => void };

export function readSiteWorkspaceAllowlist(env: NodeJS.ProcessEnv): SiteWorkspaceAllowlist {
  return parseSiteWorkspaceAllowlist(env[SITE_WORKSPACES_ENV]);
}

/** 起動時に読み、 未設定・形式違いをログで知らせる。 */
export function loadSiteWorkspaceAllowlist(env: NodeJS.ProcessEnv, log: Log): SiteWorkspaceAllowlist {
  const allowlist = readSiteWorkspaceAllowlist(env);
  if (allowlist.rejected > 0) log.warn(`site workspaces: ${SITE_WORKSPACES_ENV} has ${allowlist.rejected} invalid entr${allowlist.rejected === 1 ? "y" : "ies"}; ignored`);
  if (allowlist.entries.length === 0) {
    log.warn(`site workspaces: ${SITE_WORKSPACES_ENV} is unset; spawns and inquiries from HQ are refused on this site (fail-closed)`);
  }
  return allowlist;
}

async function isDirectory(path: string): Promise<boolean> {
  return stat(path).then((info) => info.isDirectory(), () => false);
}

function isInside(root: string, candidate: string): boolean {
  const rel = relative(root, candidate);
  return rel !== "" && rel !== ".." && !rel.startsWith(`..${sep}`) && !isAbsolute(rel);
}

/** 許可リストの 1 項目を実在するディレクトリへ解決する。 見つからなければ null。 */
export async function resolveSiteWorkspaceEntry(entry: SiteWorkspaceEntry, workspaceRoots: readonly string[]): Promise<string | null> {
  if (entry.path !== null) {
    const real = await realpath(entry.path).catch(() => null);
    return real && await isDirectory(real) ? real : null;
  }
  for (const root of workspaceRoots) {
    try {
      const realRoot = await realpath(root);
      const candidate = await realpath(resolvePath(realRoot, entry.key));
      if (isInside(realRoot, candidate) && await isDirectory(candidate)) return candidate;
    } catch { /* 無いルート・読めないルートは飛ばす (作業ルートの外へは落ちない)。 */ }
  }
  return null;
}

/**
 * 許可リストの各項目を起動時に 1 回だけ実体のパスへ解決して固定する。 広すぎる場所 (ドライブ直下・ルート・
 * ホーム・UNC) と見つからない項目は使わず、 ログで知らせる (パスはログにだけ出し、 本社へは返さない)。
 */
export async function pinSiteWorkspaces(input: {
  allowlist: SiteWorkspaceAllowlist;
  workspaceRoots: readonly string[];
  homeDir: string | null;
  log: Log;
}): Promise<PinnedSiteWorkspaces> {
  const paths = new Map<string, string>();
  for (const entry of input.allowlist.entries) {
    const real = await resolveSiteWorkspaceEntry(entry, input.workspaceRoots);
    if (!real) {
      input.log.warn(`site workspaces: entry "${entry.key}" was not found; it is not used until restart`);
      continue;
    }
    if (isUnsafeSiteWorkspacePath(real, input.homeDir)) {
      input.log.warn(`site workspaces: entry "${entry.key}" points at a drive root, home or network path; it is not used`);
      continue;
    }
    paths.set(entry.key.toLowerCase(), real);
  }
  return { allowlist: input.allowlist, paths };
}

/** 固定した許可リストから選ぶ。 実行時は、 固定したパスが今も同じ実体のディレクトリかだけを確かめる。 */
export function createSiteWorkspaceResolver(pinned: () => PinnedSiteWorkspaces): SiteWorkspaceResolver {
  return async (requestedKey) => {
    const current = pinned();
    const selection = selectSiteWorkspace(current.allowlist, requestedKey);
    if (!selection.ok) return { ok: false, error: siteWorkspaceRefusal(selection.reason, requestedKey) };
    const cwd = current.paths.get(selection.entry.key.toLowerCase());
    const real = cwd ? await realpath(cwd).catch(() => null) : null;
    if (!cwd || real !== cwd || !await isDirectory(cwd)) return { ok: false, error: siteWorkspaceRefusal("missing", selection.entry.key) };
    return { ok: true, key: selection.entry.key, cwd };
  };
}
