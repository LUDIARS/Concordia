/**
 * 相談の始めの通知 (純関数)。 最初の回答より前に、 相談部屋へ Cc の発言として 1 度だけ出す。
 *
 * 入れるもの (spec org-key-budget §8.2・tech-consultation §6.7):
 * 1. 応答は AI が作っていること。
 * 2. 内容は正しいとは限らないので、 自分で確かめること。
 * 3. 発言と添付が AI 事業者 (Anthropic。 開けたときは OpenAI) へ送られること。
 * - 相談は技術相談に限り、 法律・医療・金融などの個別の助言には及ばないこと (有資格者へ相談する案内)。
 * - 18 歳未満の方の相談は受け付けていないこと (§5.5)。
 * 金額・上限の値は書かない (CC-OKB-INV-08)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §8.2
 */
import type { ConsultApiSessionMetadata } from "./consult-api-session.js";

const VENDOR_NAME: Record<ConsultApiSessionMetadata["vendor"], string> = {
  anthropic: "Anthropic",
  openai: "OpenAI",
};

/** 通知の最初の行 (transcript にもう出したかを見分けるのに使う)。 */
export const CONSULT_OPENING_NOTICE_HEAD = "【この相談について】";

export function consultOpeningNotice(vendor: ConsultApiSessionMetadata["vendor"]): string {
  return [
    CONSULT_OPENING_NOTICE_HEAD,
    `- 回答は AI (${VENDOR_NAME[vendor]} のモデル) が作ります。`,
    "- 回答は正しいとは限りません。内容はご自身で確かめてからお使いください。",
    `- 相談の発言と添付は、回答を作るために AI 事業者 (${VENDOR_NAME[vendor]}) へ送られます。`,
    "- この相談は技術の相談に限ります。法律・医療・金融などの個別の助言はできません。そうしたご相談は資格のある専門家にお尋ねください。",
    "- 18 歳未満の方の相談は受け付けていません。",
  ].join("\n");
}

/** transcript に始めの通知がもう出ているか。 */
export function hasOpeningNotice(entries: ReadonlyArray<{ payload: unknown }>): boolean {
  return entries.some((entry) => {
    const payload = entry.payload as { role?: unknown; text?: unknown } | null;
    return payload?.role === "assistant" && typeof payload.text === "string" && payload.text.startsWith(CONSULT_OPENING_NOTICE_HEAD);
  });
}
