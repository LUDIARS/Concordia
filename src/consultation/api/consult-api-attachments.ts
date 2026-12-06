/**
 * 相談部屋の添付を Cc が読み込んで、 発言に添える (adapter)。
 *
 * CLI の相談はモデルがファイル読取 (Read) で添付を開いていた。 API の相談ではモデルにファイルを開かせず、
 * Cc が相談者の添付の置き場所 (consult-attachments.ts) の中のファイルだけを読み、 画像・PDF・文字として発言に添える。
 * 置き場所の外のパスは、 本文に書かれていても読まない。
 * 種類は拡張子だけで決めず、 中身でも確かめる (画像・PDF は先頭の印、 文字は UTF-8 として読めて NUL を含まないこと)。
 * 添付は、 その添付を書いた発言のターンでだけ送る (後のターンの履歴には添えない。 runner が最新の発言だけを読む)。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §7
 */
import { readFile, stat } from "node:fs/promises";
import { basename, extname } from "node:path";
import { isConsultAttachmentPath } from "../consult-attachments.js";
import { attachmentPathsInText } from "./consult-api-history.js";
import type { ConsultAttachmentPart } from "./consult-api-types.js";

/** 画像 1 枚の上限 (Anthropic の画像の上限 5 MB に合わせる)。 */
export const CONSULT_IMAGE_MAX_BYTES = 5 * 1024 * 1024;
/** PDF 1 つの上限。 */
export const CONSULT_PDF_MAX_BYTES = 20 * 1024 * 1024;
/** 文字のファイル 1 つの上限 (ファイルの大きさ)。 */
export const CONSULT_TEXT_MAX_BYTES = 1024 * 1024;
/** 文字のファイル 1 つの上限 (添える文字数。 超えた分は切る)。 */
export const CONSULT_TEXT_MAX_CHARS = 50_000;
/** 1 回の呼び出しで添える添付の合計の上限 (古い発言の添付から外す)。 */
export const CONSULT_ATTACHMENT_TOTAL_MAX_BYTES = 30 * 1024 * 1024;

const IMAGE_TYPES: Readonly<Record<string, "image/png" | "image/jpeg" | "image/gif" | "image/webp">> = {
  ".png": "image/png", ".jpg": "image/jpeg", ".jpeg": "image/jpeg", ".gif": "image/gif", ".webp": "image/webp",
};
const TEXT_EXTENSIONS = new Set([
  ".txt", ".md", ".markdown", ".csv", ".tsv", ".json", ".yaml", ".yml", ".xml", ".html", ".htm", ".log",
  ".js", ".ts", ".tsx", ".jsx", ".py", ".cs", ".java", ".c", ".cpp", ".h", ".hpp", ".go", ".rs", ".rb", ".php",
  ".sh", ".ps1", ".bat", ".ini", ".toml", ".cfg", ".sql", ".css", ".scss", ".lua", ".shader", ".glsl", ".hlsl",
]);

export interface ConsultAttachmentReadPorts {
  readFile(path: string): Promise<Buffer>;
  size(path: string): Promise<number>;
}

const nodePorts: ConsultAttachmentReadPorts = {
  readFile: (path) => readFile(path),
  size: async (path) => (await stat(path)).size,
};

type ImageMediaType = "image/png" | "image/jpeg" | "image/gif" | "image/webp";

/** 画像の中身の先頭の印から形式を決める (純関数)。 画像でなければ null。 */
export function sniffImageType(data: Uint8Array): ImageMediaType | null {
  const at = (offset: number, bytes: readonly number[]) => bytes.every((b, i) => data[offset + i] === b);
  if (at(0, [0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a])) return "image/png";
  if (at(0, [0xff, 0xd8, 0xff])) return "image/jpeg";
  if (at(0, [0x47, 0x49, 0x46, 0x38])) return "image/gif";
  if (at(0, [0x52, 0x49, 0x46, 0x46]) && at(8, [0x57, 0x45, 0x42, 0x50])) return "image/webp";
  return null;
}

/** PDF の先頭の印 (%PDF-) があるか (純関数)。 */
export function looksLikePdf(data: Uint8Array): boolean {
  return [0x25, 0x50, 0x44, 0x46, 0x2d].every((b, i) => data[i] === b);
}

/** 文字のファイルとして読めるか (UTF-8 として正しく、 NUL を含まない)。 読めれば本文、 読めなければ null (純関数)。 */
export function decodeTextAttachment(data: Uint8Array): string | null {
  if (data.includes(0)) return null;
  try {
    return new TextDecoder("utf-8", { fatal: true }).decode(data);
  } catch {
    return null;
  }
}

/** 拡張子から読み方を決める (純関数)。 対応しない形式は null。 */
export function consultAttachmentKind(path: string): "image" | "pdf" | "text" | null {
  const ext = extname(path).toLowerCase();
  if (IMAGE_TYPES[ext]) return "image";
  if (ext === ".pdf") return "pdf";
  return TEXT_EXTENSIONS.has(ext) ? "text" : null;
}

async function readOne(path: string, ports: ConsultAttachmentReadPorts): Promise<{ part: ConsultAttachmentPart; bytes: number }> {
  const name = basename(path);
  const kind = consultAttachmentKind(path);
  if (!kind) return { part: { kind: "missing", name, reason: "対応していない形式" }, bytes: 0 };
  let size: number;
  try {
    size = await ports.size(path);
  } catch {
    return { part: { kind: "missing", name, reason: "保存先にありません (相談の後で片付けられた可能性があります)" }, bytes: 0 };
  }
  const limit = kind === "image" ? CONSULT_IMAGE_MAX_BYTES : kind === "pdf" ? CONSULT_PDF_MAX_BYTES : CONSULT_TEXT_MAX_BYTES;
  if (size > limit) return { part: { kind: "missing", name, reason: "大きすぎるため添えられません" }, bytes: 0 };
  const data = await ports.readFile(path);
  if (data.length > limit) return { part: { kind: "missing", name, reason: "大きすぎるため添えられません" }, bytes: 0 };
  const mismatch = { part: { kind: "missing" as const, name, reason: "中身が拡張子の形式と合わないため添えられません" }, bytes: 0 };
  if (kind === "image") {
    const mediaType = sniffImageType(data);
    if (!mediaType) return mismatch;
    return { part: { kind: "image", name, mediaType, base64: data.toString("base64") }, bytes: data.length };
  }
  if (kind === "pdf") {
    if (!looksLikePdf(data)) return mismatch;
    return { part: { kind: "pdf", name, base64: data.toString("base64") }, bytes: data.length };
  }
  const text = decodeTextAttachment(data);
  if (text === null) return mismatch;
  const truncated = text.length > CONSULT_TEXT_MAX_CHARS;
  const body = truncated ? text.slice(0, CONSULT_TEXT_MAX_CHARS) : text;
  return { part: { kind: "text", name, text: body, truncated }, bytes: Buffer.byteLength(body) };
}

/**
 * 発言の本文に書かれた添付のうち、 置き場所の中のものを読み込む。 置き場所が無い (Discord 以外の相談) なら何も添えない。
 * `budget` は呼び出し全体で共有する残りバイト数 (新しい発言から先に読むと、 古い添付から外れる)。
 */
export async function readConsultAttachments(
  text: string,
  attachmentDir: string | null,
  budget: { remaining: number },
  ports: ConsultAttachmentReadPorts = nodePorts,
): Promise<ConsultAttachmentPart[]> {
  if (!attachmentDir) return [];
  const parts: ConsultAttachmentPart[] = [];
  for (const path of attachmentPathsInText(text)) {
    if (!isConsultAttachmentPath(path, attachmentDir)) continue;
    let read: { part: ConsultAttachmentPart; bytes: number };
    try {
      read = await readOne(path, ports);
    } catch {
      read = { part: { kind: "missing", name: basename(path), reason: "読み込めませんでした" }, bytes: 0 };
    }
    if (read.bytes > budget.remaining) {
      parts.push({ kind: "missing", name: read.part.name, reason: "添付の合計が上限を超えたため、 この呼び出しでは添えていません" });
      continue;
    }
    budget.remaining -= read.bytes;
    parts.push(read.part);
  }
  return parts;
}
