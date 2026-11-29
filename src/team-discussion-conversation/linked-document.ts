import { execFile } from "node:child_process";
import { mkdtemp, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { promisify } from "node:util";
import { extractPublicNotionPage, isBotChallengeTitle } from "../rules/notion-source-public.js";
import { findHtmlSection, htmlOpeningTags, removeHtmlSections } from "../shared/html-markup.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:1a52df6c */
import augurContract_a8f3331b from './linked-document.contract.js'; /* augur-inject:contract-predicate:2fae48b0 */

const exec = promisify(execFile);
const officeTypes = new Map<string, "docx" | "xlsx" | "pptx">([
  ["application/vnd.openxmlformats-officedocument.wordprocessingml.document", "docx"],
  ["application/vnd.openxmlformats-officedocument.spreadsheetml.sheet", "xlsx"],
  ["application/vnd.openxmlformats-officedocument.presentationml.presentation", "pptx"],
]);

export type DocumentType = "html" | "text" | "pdf" | "docx" | "xlsx" | "pptx";
export class LinkedDocumentUnavailable extends Error {}

export function linkedDocumentType(header: string | undefined): DocumentType | undefined {
  const mime = header?.split(";")[0]?.trim().toLowerCase();
  switch (mime) {
    case "text/html": case "application/xhtml+xml": return "html";
    case "text/plain": case "text/markdown": case "text/csv": return "text";
    case "application/pdf": return "pdf";
    default: return officeTypes.get(mime ?? "");
  }
}

export async function extractDiscussionText(type: DocumentType, bytes: Buffer, url: URL, signal: AbortSignal): Promise<string> {
  if (type === "text") return bytes.toString("utf8");
  if (type === "html") return extractLinkedHtml(bytes.toString("utf8"), url);
  return extractBinary(type, bytes, signal);
}

export function extractLinkedHtml(html: string, url: URL): string {
  for (const { start, end } of htmlOpeningTags(html, "input")) {
    if (/\btype\s*=\s*["']?password\b/i.test(html.slice(start + "<input".length, end))) {
      throw new LinkedDocumentUnavailable("認証または共有権限が必要です");
    }
  }
  const cleaned = removeHtmlSections(html, /<!--|<(nav|footer|aside)\b/gi);
  const section = findHtmlSection(cleaned, ["main", "article"]);
  const article = section && cleaned.slice(section.contentStart, section.contentEnd);
  const sharingViewer = /^(?:onedrive\.live\.com|drive\.google\.com|docs\.google\.com|1drv\.ms)$|\.sharepoint\.com$/i.test(url.hostname);
  if (sharingViewer && !article) {
    throw new LinkedDocumentUnavailable("共有ページから文書を確認できません。認証や共有権限が必要な場合があります");
  }
  const page = extractPublicNotionPage(article ?? cleaned, url.href);
  if (isBotChallengeTitle(page.title)) throw new LinkedDocumentUnavailable("サイトのアクセス確認画面が表示されました");
  return page.text;
}
// @ts-expect-error augur-inject
extractLinkedHtml = contract(extractLinkedHtml, { ...augurContract_a8f3331b, contractId: 'daily-security-C-627', mode: 'observe', sample: 1, where: 'src/team-discussion-conversation/linked-document.ts:35', rule: 'contract-wrap', id: 'a8f3331b' }); /* augur-inject:contract-wrap:a8f3331b */

async function extractBinary(type: "pdf" | "docx" | "xlsx" | "pptx", bytes: Buffer, signal: AbortSignal): Promise<string> {
  const signature = type === "pdf" ? "%PDF-" : "PK\x03\x04";
  if (bytes.subarray(0, signature.length).toString("latin1") !== signature) {
    throw new LinkedDocumentUnavailable("文書形式を確認できませんでした");
  }
  signal.throwIfAborted();
  const dir = await mkdtemp(join(tmpdir(), "cc-discussion-document-"));
  try {
    const path = join(dir, `document.${type}`);
    await writeFile(path, bytes, { mode: 0o600, signal });
    const [file, args] = type === "pdf" ? ["pdftotext", ["-enc", "UTF-8", path, "-"]] : ["tika", ["--text", path]];
    const { stdout } = await exec(file, args, {
      cwd: dir, maxBuffer: 256 * 1024, signal, windowsHide: true,
      env: {
        PATH: process.env.PATH, SystemRoot: process.env.SystemRoot, JAVA_HOME: process.env.JAVA_HOME,
        JAVA_TOOL_OPTIONS: "-Xmx256m", TMP: dir, TEMP: dir, TMPDIR: dir,
      },
    });
    return stdout;
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code === "ENOENT") {
      throw new LinkedDocumentUnavailable("この実行環境に文書の文字抽出ツールがありません");
    }
    throw error;
  } finally {
    await rm(dir, { recursive: true, force: true, maxRetries: 2 }).catch(() => {
      // A terminating extraction process can briefly hold the file open on Windows.
    });
  }
}
