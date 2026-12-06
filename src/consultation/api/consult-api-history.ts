/**
 * API で動かす相談の会話の履歴を、 セッションの transcript (transcript_logs) から組み立てる (純関数)。
 *
 * 履歴は Cc が持つ。 置き場所は他のセッションと同じ transcript_logs で、 保存期間・退避は
 * spec/data/log-retention.md (T8) の本文の扱いにそのまま従う (専用の保存場所を作らない)。
 * - 相談者の発言 (role=user) と、 相談者に返した回答 (role=assistant かつ phase=final_answer) だけを使う。
 *   情報保護の判定で差し替えた拒否文も、 相談者が見たものなので履歴に残す。
 * - 前のターンの考える過程 (thinking)・道具の呼び出しは持ち越さない (文字の発言だけを渡す)。
 * - 先頭は相談者の発言にする (API の決まり)。 同じ役の発言が続くときは 1 つにまとめる。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §6
 */
import type { ConsultTurn } from "./consult-api-types.js";

export interface TranscriptEntryView {
  kind: string;
  payload: unknown;
}

/** 1 フレーム分の発言 (使わないフレームは null)。 */
export function consultTurnOfFrame(entry: TranscriptEntryView): { role: "user" | "assistant"; text: string } | null {
  if (entry.kind !== "text" || !entry.payload || typeof entry.payload !== "object") return null;
  const payload = entry.payload as { role?: unknown; text?: unknown; phase?: unknown };
  if (typeof payload.text !== "string" || !payload.text.trim()) return null;
  if (payload.role === "user") return { role: "user", text: payload.text };
  if (payload.role === "assistant" && payload.phase === "final_answer") return { role: "assistant", text: payload.text };
  return null;
}

/** transcript の並び (古い順) から会話の履歴を作る。 添付はまだ読み込まない (attachments は空)。 */
export function consultHistoryFromTranscript(entries: readonly TranscriptEntryView[]): ConsultTurn[] {
  const turns: ConsultTurn[] = [];
  for (const entry of entries) {
    const turn = consultTurnOfFrame(entry);
    if (!turn) continue;
    if (turns.length === 0 && turn.role !== "user") continue;
    const last = turns[turns.length - 1];
    if (last && last.role === turn.role) {
      turns[turns.length - 1] = { ...last, text: `${last.text}\n\n${turn.text}` };
    } else {
      turns.push({ role: turn.role, text: turn.text, attachments: [] });
    }
  }
  return turns;
}

/**
 * 発言の本文に書かれた添付の保存先 (Discord の受け口が `- <パス>` または `- <パス> (元の名前: …)` の行で書く) を取り出す。
 * 置き場所の中かどうかはここでは見ない (呼び出し側が isConsultAttachmentPath で確かめる)。
 */
export function attachmentPathsInText(text: string): string[] {
  const paths: string[] = [];
  for (const line of text.split(/\r?\n/)) {
    const match = /^- (.+?)(?: \(元の名前: .*\))?$/.exec(line.trim());
    const path = match?.[1]?.trim();
    if (path && /^(?:[A-Za-z]:[\\/]|\/)/.test(path) && !paths.includes(path)) paths.push(path);
  }
  return paths;
}
