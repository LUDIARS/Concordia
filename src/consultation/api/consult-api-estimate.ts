/**
 * 相談 API の 1 回の呼び出しの要求本文から、 組織キー予算の見積もりに渡す入力の部品を作る (純関数)。
 *
 * - 画像 (Anthropic の `image`・OpenAI の `input_image`) は 1 枚として数える (見積もりは 1 枚 10,000)。
 * - PDF (Anthropic の `document`・OpenAI の `input_file`) はページ数を数えて渡す。 数えられなければ null
 *   (見積もりは 100 ページ = 1,000,000 で、 1M の文脈の上限と同じ)。
 * - それ以外 (system・履歴・道具の定義・前の応答のブロック・道具の結果) は JSON の文字列として数える。
 * - 入力のトークン数は文脈の上限 (CONSULT_CONTEXT_WINDOW_TOKENS) を超えない (超える要求は API が受けず、 費用にならない)。
 * - 圧縮された PDF のオブジェクトは非同期に展開する (呼び出しのたびに通るので、 イベントループを止めない)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.2 の 1
 */
import { promisify } from "node:util";
import { inflate } from "node:zlib";
import { inputTokensUpperBound, type EstimateInputPart } from "../../org-budget/budget-estimate.js";

/** 相談のモデル (Opus 5.5 など) の文脈の上限。 1 回の呼び出しの入力はこれを超えない。 */
export const CONSULT_CONTEXT_WINDOW_TOKENS = 1_000_000;
/** PDF の中の圧縮されたオブジェクトを展開するときの上限 (展開の爆弾を避ける)。 */
const PDF_INFLATE_LIMIT_BYTES = 32 * 1024 * 1024;
const inflateAsync = promisify(inflate) as (buffer: Uint8Array, options: { maxOutputLength: number }) => Promise<Buffer>;

function maxPagesCount(text: string): number | null {
  let max: number | null = null;
  const typePages = /\/Type\s*\/Pages(?![A-Za-z0-9])/g;
  for (let match = typePages.exec(text); match; match = typePages.exec(text)) {
    // ページの木の節 (/Type /Pages) の近くの /Count を見る。 一番大きいのが根 (全部のページ数)。
    const window = text.slice(Math.max(0, match.index - 400), match.index + 400);
    for (const count of window.matchAll(/\/Count\s+(\d{1,6})/g)) {
      const n = Number(count[1]);
      if (max === null || n > max) max = n;
    }
  }
  return max;
}

function pageObjectCount(text: string): number {
  return [...text.matchAll(/\/Type\s*\/Page(?![A-Za-z0-9])/g)].length;
}

/** 圧縮されたオブジェクトの入れ物 (/Type /ObjStm) を展開した中身。 */
async function objectStreams(raw: string, bytes: Uint8Array): Promise<string[]> {
  const out: string[] = [];
  const marker = /\/Type\s*\/ObjStm(?![A-Za-z0-9])/g;
  let total = 0;
  for (let match = marker.exec(raw); match; match = marker.exec(raw)) {
    const start = raw.indexOf("stream", match.index);
    if (start < 0) break;
    let dataStart = start + "stream".length;
    if (raw[dataStart] === "\r") dataStart += 1;
    if (raw[dataStart] === "\n") dataStart += 1;
    const end = raw.indexOf("endstream", dataStart);
    if (end < 0) break;
    try {
      const inflated = await inflateAsync(bytes.subarray(dataStart, end), { maxOutputLength: PDF_INFLATE_LIMIT_BYTES - total });
      total += inflated.length;
      out.push(inflated.toString("latin1"));
    } catch {
      // 展開できない入れ物は飛ばす (数えられなければ全体が null になり、 多めに見積もる)。
    }
    if (total >= PDF_INFLATE_LIMIT_BYTES) break;
    marker.lastIndex = end;
  }
  return out;
}

/** PDF のページ数 (多めに数える)。 数えられなければ null。 */
export async function countPdfPages(bytes: Uint8Array): Promise<number | null> {
  const raw = Buffer.from(bytes.buffer, bytes.byteOffset, bytes.byteLength).toString("latin1");
  const texts = [raw, ...(await objectStreams(raw, bytes))];
  let pages: number | null = null;
  for (const text of texts) {
    const counted = maxPagesCount(text);
    const objects = pageObjectCount(text);
    const best = Math.max(counted ?? 0, objects);
    if (best > 0 && (pages === null || best > pages)) pages = best;
  }
  return pages;
}

async function pdfPagesFromBase64(data: unknown): Promise<number | null> {
  if (typeof data !== "string" || !data) return null;
  return countPdfPages(Buffer.from(data, "base64"));
}

const DATA_URL_PDF = /^data:application\/pdf;base64,/;

/** 要求本文から見積もりの部品を作る。 */
export async function requestEstimateParts(body: unknown): Promise<EstimateInputPart[]> {
  const parts: EstimateInputPart[] = [];
  const pdfs: Array<{ index: number; data: unknown }> = [];
  const text = JSON.stringify(body, (_key, value: unknown) => {
    if (!value || typeof value !== "object" || Array.isArray(value)) return value;
    const v = value as Record<string, unknown>;
    const source = v.source && typeof v.source === "object" ? v.source as Record<string, unknown> : null;
    if (v.type === "image" || v.type === "input_image") {
      parts.push({ kind: "image" });
      return "[image]";
    }
    if (v.type === "document" && source?.type === "base64" && source.media_type === "application/pdf") {
      pdfs.push({ index: parts.length, data: source.data });
      parts.push({ kind: "pdf", pages: null });
      return "[pdf]";
    }
    if (v.type === "input_file" && typeof v.file_data === "string" && DATA_URL_PDF.test(v.file_data)) {
      pdfs.push({ index: parts.length, data: v.file_data.replace(DATA_URL_PDF, "") });
      parts.push({ kind: "pdf", pages: null });
      return "[pdf]";
    }
    return value;
  });
  for (const pdf of pdfs) parts[pdf.index] = { kind: "pdf", pages: await pdfPagesFromBase64(pdf.data) };
  parts.push({ kind: "text", text: text ?? "" });
  return parts;
}

/** 入力のトークン数の上限 (文脈の上限で抑える)。 */
export function requestInputTokensUpperBound(parts: readonly EstimateInputPart[]): number {
  return Math.min(inputTokensUpperBound(parts), CONSULT_CONTEXT_WINDOW_TOKENS);
}
