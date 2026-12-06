/**
 * 拠点の作業場所の許可リスト (純関数のみ)。
 *
 * 本社は拠点の作業ディレクトリを指定できない (設計 v0.4 §6 Capability、 別アカウント方針レビュー C4)。
 * 本社が送るのは許可リストのキー (リポジトリ名など) だけで、 実際の場所は拠点が自分の許可リストから選ぶ。
 * 許可リストは拠点の env (`CONCORDIA_FEDERATION_ALLOWED_WORKSPACES`) だけで決め、 本社・設定画面・AI セッション
 * からは変えられない。 env を読むのは adapter (`site-workspace-env.ts`) の役目。
 *
 * 書式: `;`・`,`・改行で区切った項目の並び。 1 項目は次のどちらか。
 *   `<key>`         … 拠点の作業ルート直下の同名のディレクトリ (従来の `project` 指定と同じ解決)。
 *   `<key>=<path>`  … 絶対パスで指定したディレクトリ。
 * 未設定なら何も許さない (fail-closed): 本社からの起動・調査は拠点で止まる。
 *
 * @implements spec/feature/federation-link.md §作業場所の許可リスト (SPEC-FED-SITE-WORKSPACES)
 */

/** 許可リストのキー。 spawn-session の project 名・調査の project と同じ形。 */
export const SITE_WORKSPACE_KEY = /^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$/;

export interface SiteWorkspaceEntry {
  key: string;
  /** 絶対パス指定。 null なら作業ルート直下の `key` を探す。 */
  path: string | null;
}

export interface SiteWorkspaceAllowlist {
  entries: readonly SiteWorkspaceEntry[];
  /** 形式の違う項目 (起動時のログで知らせる)。 値は出さず件数だけ使う。 */
  rejected: number;
}

function isAbsolutePath(value: string): boolean {
  return /^[A-Za-z]:[\\/]/.test(value) || value.startsWith("/") || value.startsWith("\\\\");
}

export function parseSiteWorkspaceAllowlist(raw: string | undefined): SiteWorkspaceAllowlist {
  const entries: SiteWorkspaceEntry[] = [];
  const seen = new Set<string>();
  let rejected = 0;
  for (const token of (raw ?? "").split(/[;,\r\n]+/)) {
    const item = token.trim();
    if (!item) continue;
    const eq = item.indexOf("=");
    const key = (eq < 0 ? item : item.slice(0, eq)).trim();
    const path = eq < 0 ? null : item.slice(eq + 1).trim();
    if (!SITE_WORKSPACE_KEY.test(key) || seen.has(key.toLowerCase()) || (path !== null && !isAbsolutePath(path))) {
      rejected += 1;
      continue;
    }
    seen.add(key.toLowerCase());
    entries.push({ key, path });
  }
  return { entries, rejected };
}

export type SiteWorkspaceSelection =
  | { ok: true; entry: SiteWorkspaceEntry }
  | { ok: false; reason: "not_configured" | "key_required" | "invalid_key" | "not_allowed" };

/**
 * 本社が名指ししたキーから拠点の作業場所を選ぶ。 キーが無いときは、 許可リストが 1 件だけならそれを使い、
 * 複数あれば選ばない (本社の指定が無いのに拠点が勝手に広い場所を選ばない)。 キーの大文字小文字は区別しない。
 */
export function selectSiteWorkspace(allowlist: SiteWorkspaceAllowlist, requestedKey: string | undefined): SiteWorkspaceSelection {
  if (allowlist.entries.length === 0) return { ok: false, reason: "not_configured" };
  const key = requestedKey?.trim();
  if (!key) return allowlist.entries.length === 1 ? { ok: true, entry: allowlist.entries[0]! } : { ok: false, reason: "key_required" };
  if (!SITE_WORKSPACE_KEY.test(key)) return { ok: false, reason: "invalid_key" };
  const entry = allowlist.entries.find((candidate) => candidate.key.toLowerCase() === key.toLowerCase());
  return entry ? { ok: true, entry } : { ok: false, reason: "not_allowed" };
}

/** 選べなかった理由の説明 (本社のスレッド・調査の結果に返す。 拠点のパスは書かない)。 */
export function siteWorkspaceRefusal(reason: Extract<SiteWorkspaceSelection, { ok: false }>["reason"] | "missing", key: string | undefined): string {
  switch (reason) {
    case "not_configured": return "拠点に作業場所の許可リストが設定されていません";
    case "key_required": return "作業場所 (拠点の許可リストのキー) を指定してください";
    case "invalid_key": return "作業場所のキーの形式が正しくありません";
    case "not_allowed": return `作業場所 \`${key ?? ""}\` は拠点の許可リストにありません`;
    case "missing": return `作業場所 \`${key ?? ""}\` が拠点に見つかりません`;
  }
}

/** 作業場所に使ってはいけない広すぎる場所か (ドライブ直下・ルート・ホーム・UNC)。 解決後の実体のパスで判定する。 */
export function isUnsafeSiteWorkspacePath(path: string, homeDir: string | null): boolean {
  const normalized = path.replace(/[\\/]+$/, "");
  if (normalized === "" || /^[A-Za-z]:$/.test(normalized)) return true;
  if (/^(\\\\|\/\/)/.test(path)) return true;
  const fold = (value: string): string => value.replace(/[\\/]+/g, "/").replace(/\/+$/, "").toLowerCase();
  return Boolean(homeDir && fold(homeDir) === fold(normalized));
}
