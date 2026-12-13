/**
 * Revisor の終局通知から審査の判定を読む (純関数、 spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-06)。
 *
 * 終局かどうかの判定は既存の `revisorTerminalKind` (CC-RV-TERMINAL-01) が正本。 ここは同じ先頭行から
 * `<repository>#<number>` を取り出すだけ。
 */
import { revisorTerminalKind, type RevisorTerminalKind } from "../../shared/revisor-terminal-notice.js";

export interface Gen5ReviewVerdict {
  kind: RevisorTerminalKind;
  repository: string;
  number: number;
  /** 先頭行 (summary に使う)。 */
  headline: string;
}

const VERDICT_LABEL: Record<RevisorTerminalKind, string> = {
  merged: "Test OK で自動マージ",
  failed: "審査を完了できず",
  action_required: "マージ不可 (要対応)",
};

export function readGen5ReviewVerdict(source: string | null | undefined, text: string): Gen5ReviewVerdict | null {
  const kind = revisorTerminalKind(source, text);
  if (!kind) return null;
  const headline = text.trim().split(/\r?\n/, 1)[0] ?? "";
  const match = /:\s(\S+)#(\d+)\s/.exec(headline);
  if (!match) return null;
  return { kind, repository: match[1]!, number: Number(match[2]), headline };
}

export function gen5ReviewVerdictSummary(verdict: Gen5ReviewVerdict): string {
  return `${verdict.repository}#${verdict.number}: ${VERDICT_LABEL[verdict.kind]}`;
}
