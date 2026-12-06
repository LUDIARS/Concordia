/**
 * Claude の利用枠 (5H / 週間 / モデル別) の型と取得口。
 *
 * 2026-12-06 (別アカウント方針レビュー C1): 以前は Claude Code の資格情報ファイルから
 * トークンを読み、 Anthropic の内部用使用量 API を叩いていた。 個人ログインの資格情報を
 * Cc が読み出して使うのは方針違反なので撤去した。
 *
 * 別アカウント (組織名義の API キー) の使用量は、 将来その API 応答 (レート制限ヘッダ等) から
 * 取る前提で、 型と取得口だけを残す。 それまでは常に null (= 取れていない) を返し、
 * 呼び出し側は既存の null フォールバック (表示は "-"、 モデル選定は「不明」扱い) で動く。
 */

export interface ClaudeUsageWindow {
  /** 利用率 0-100 (%)。 */
  utilization: number;
  /** リセット時刻 (UNIX epoch sec)。 不明なら null。 */
  resetsAtSec: number | null;
}

export interface ClaudeScopedWindow {
  label: string;
  /** 利用率 0-100 (%)。 */
  utilization: number;
  /** リセット時刻 (UNIX epoch sec)。 不明なら null。 */
  resetsAtSec: number | null;
  /** severity (normal / warning / critical 等)。 表示用。 */
  severity: string | null;
}

export interface ClaudeUsageExtraCredit {
  isEnabled: boolean;
  monthlyLimit: number | null;
  usedCredits: number | null;
  utilization: number | null;
  currency: string | null;
}

export interface ClaudeUsage {
  plan: string | null;
  fiveHour: ClaudeUsageWindow | null;
  sevenDay: ClaudeUsageWindow | null;
  sevenDaySonnet: ClaudeUsageWindow | null;
  sevenDayOpus: ClaudeUsageWindow | null;
  /** Fable 級単独の週間窓。 無ければ null = 「Fable 使用量は取れない」。 */
  sevenDayFable: ClaudeUsageWindow | null;
  /** モデル / 面スコープ付きの週間枠すべて。 */
  weeklyScoped: ClaudeScopedWindow[];
  extraCredit: ClaudeUsageExtraCredit;
  fetchedAt: number;
}

export interface FetchClaudeUsageOptions {
  log?: { warn: (msg: string) => void; info?: (msg: string) => void };
}

/**
 * Claude の利用枠を返す。 資格情報ファイルは読まない。 別アカウントの API 応答から取る経路が
 * できるまでは常に null (fail-safe: 「取得しない」)。
 */
export async function fetchClaudeUsage(_opts: FetchClaudeUsageOptions = {}): Promise<ClaudeUsage | null> {
  return null;
}
