/**
 * プロジェクトを持たない相談 (子会社の相談窓口) の判定と閉じ込め (spec/feature/tech-consultation.md §6)。
 *
 * 相談課は元々プロジェクト外の質問を受ける課。 「担当プロジェクトを持たず、 ユースケースが読み取り専用」の
 * 部署は、 プロジェクトではなく相談用の作業ディレクトリ (役職ごと、 既定 E:/Document/Consult/<役職>) で起動する
 * (2026-10-02 neco 指示)。
 * 相談は Cc が API を直接呼んで動かす (spec/feature/separate-account-session.md)。 CLI の起動引数・Claude の設定・
 * 起動 env は 2026-12-06 に撤去した。 相談専用の設定フォルダ (consultClaudeConfigDir / consultCodexHome) の場所は、
 * 撤去前の CLI の相談の記録を費用の集計が読むために残す。
 *
 * 業務判断だけを持つ純関数。
 *
 * @implements SPEC-CONSULT-PROJECTLESS
 */

import { join } from "node:path";
import { consultRoleFolder } from "./consult-role.js";

export interface ProjectlessConsultInput {
  /** 部署の担当プロジェクト。 */
  projects: readonly string[];
  /** 部署のユースケース。 未設定なら null。 */
  useCase: { work_mode: string; archived_at: number | null } | null;
}

/** 担当プロジェクトが無く、 稼働中のユースケースが読み取り専用の部署か。 */
export function isProjectlessConsultDepartment(input: ProjectlessConsultInput): boolean {
  return input.projects.length === 0
    && input.useCase !== null
    && input.useCase.archived_at === null
    && input.useCase.work_mode === "read-only";
}

/**
 * 相談専用の Claude 設定フォルダ (`<root>/.claude-config`)。 `CLAUDE_CONFIG_DIR` で渡し、 利用者の
 * ~/.claude (Castra のワークフローを含むスキル・CLAUDE.md・設定) を読ませない。 ログイン情報もここに持つ
 * (初回は人が `CLAUDE_CONFIG_DIR=<このフォルダ> claude` でログインする)。
 */
export function consultClaudeConfigDir(root: string): string {
  return join(root, ".claude-config");
}

/**
 * Astra (codex) の相談専用の CODEX_HOME (`<root>/.codex-home`)。 利用者の ~/.codex (AGENTS.md・スキル・フック・MCP) を
 * 読ませない。 ログイン情報 (auth.json) もここに持つ (初回は人が `CODEX_HOME=<このフォルダ> codex login` でログインする)。
 */
export function consultCodexHome(root: string): string {
  return join(root, ".codex-home");
}

/**
 * 相談の作業ディレクトリ。 役職ごとに 1 つ (`<root>/<役職フォルダ>`)。 役職フォルダごとにスキルとメモリを
 * 使い分ける (2026-10-02 neco 指示)。 本社・子会社で分けない。
 */
export function consultRoleWorkspace(root: string, roleTitle: string | null | undefined): string {
  return join(root, consultRoleFolder(roleTitle));
}

/**
 * 相談者のデータの置き場所 (`<役職フォルダ>/<Discord の個人 ID>`)。 Discord 以外からの起動 (ID が無い) は null。
 * ID は数字だけを受ける (パスを作るため)。
 */
export function consultPersonalDataDir(roleWorkspace: string, discordUserId: string | null | undefined): string | null {
  const id = discordUserId?.trim() ?? "";
  return /^\d{5,32}$/.test(id) ? join(roleWorkspace, id) : null;
}

/**
 * そのパスが相談用ディレクトリの中か (役職フォルダ・相談者のデータフォルダ)。 相談セッションの判定に使う
 * (ブランチ切替の案内を出さない。 2026-10-03 neco 指示「相談窓口へのブランチ切り替えは通知しないで」)。
 */
export function isInConsultWorkspace(path: string | null | undefined, root: string | null | undefined): boolean {
  if (!path || !root) return false;
  const norm = (p: string) => p.replace(/\\/g, "/").replace(/\/+$/, "").toLowerCase();
  const target = norm(path);
  const base = norm(root);
  return target === base || target.startsWith(`${base}/`);
}
