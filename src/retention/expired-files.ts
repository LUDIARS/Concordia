/**
 * 退避先ディレクトリのうち、保存期間を過ぎたファイルを選ぶ (純関数)。
 *
 * 時刻はまずファイル名から読む。名前の時刻は書き出した時点 (zip) / 最後の発言の日 (チャンネル
 * アーカイブ) で、コピーや展開で変わる mtime より確か。名前から読めないときだけ mtime を使う。
 * 拡張子が合わないファイルは消さない (同じ場所に置かれた別物を巻き込まない)。
 *
 * SRP: 選ぶだけ。読み出し・削除は file-pruner。
 */

export type ArchiveFileKind = "log-archive" | "channel-archive" | "delegation-prompt";

export interface ArchiveDirEntry {
  readonly name: string;
  readonly isFile: boolean;
  readonly mtimeMs: number;
}

const EXTENSION: Readonly<Record<ArchiveFileKind, string>> = {
  "log-archive": ".zip",
  "channel-archive": ".md",
  // 委託の初回指示 (delegation-prompts/<uuid>.md、 src/delegation/service.ts)。 名前に時刻が無いので mtime で判定する。
  "delegation-prompt": ".md",
};

/** `transcript_logs-20260820-101500-123.zip` (log-archive.ts の archiveFileName、ローカル時刻)。同じミリ秒に重なった退避は末尾に `-2` などが付く。 */
const LOG_ARCHIVE_STAMP = /-(\d{4})(\d{2})(\d{2})-(\d{2})(\d{2})(\d{2})(?:-\d{3}(?:-\d+)?)?\.zip$/;
/** `<チャンネル名>-<チャンネル ID>-2026-08-20.md` (session-channel.ts の exportChannelLog、UTC の日付)。 */
const CHANNEL_ARCHIVE_DAY = /-(\d{4})-(\d{2})-(\d{2})\.md$/;

/** ファイル名に書かれた時刻 (ms)。読めなければ null。 */
export function archiveFileTimestamp(kind: ArchiveFileKind, name: string): number | null {
  if (kind === "log-archive") {
    const m = LOG_ARCHIVE_STAMP.exec(name);
    if (!m) return null;
    const [y, mo, d, h, mi, s] = m.slice(1).map(Number);
    const local = new Date(y, mo - 1, d, h, mi, s);
    return local.getFullYear() === y && local.getMonth() === mo - 1 && local.getDate() === d ? local.getTime() : null;
  }
  if (kind === "delegation-prompt") return null;
  const m = CHANNEL_ARCHIVE_DAY.exec(name);
  if (!m) return null;
  const [y, mo, d] = m.slice(1).map(Number);
  const utc = new Date(Date.UTC(y, mo - 1, d));
  // 2026-02-31 のように繰り上がる日付は読めないものとして扱う (mtime に回す)。
  return utc.getUTCFullYear() === y && utc.getUTCMonth() === mo - 1 && utc.getUTCDate() === d ? utc.getTime() : null;
}

/** `cutoffMs` より古いファイルの名前。並びは入力のまま。 */
export function selectExpiredArchiveFiles(
  kind: ArchiveFileKind,
  entries: readonly ArchiveDirEntry[],
  cutoffMs: number,
): string[] {
  const extension = EXTENSION[kind];
  const expired: string[] = [];
  for (const entry of entries) {
    if (!entry.isFile || !entry.name.endsWith(extension)) continue;
    const ts = archiveFileTimestamp(kind, entry.name) ?? entry.mtimeMs;
    if (ts < cutoffMs) expired.push(entry.name);
  }
  return expired;
}
