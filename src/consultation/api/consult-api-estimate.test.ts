import { deflateSync } from "node:zlib";
import { describe, expect, it } from "vitest";
import { ESTIMATE_IMAGE_TOKENS, ESTIMATE_PDF_PAGE_TOKENS, ESTIMATE_PDF_UNKNOWN_PAGES } from "../../org-budget/budget-estimate.js";
import { anthropicContentOf, anthropicRequestBody } from "./anthropic-consult-client.js";
import { CONSULT_CONTEXT_WINDOW_TOKENS, countPdfPages, requestEstimateParts, requestInputTokensUpperBound } from "./consult-api-estimate.js";
import { openAiInputOf, openAiRequestBody } from "./openai-consult-client.js";
import type { ConsultAttachmentPart } from "./consult-api-types.js";

function pdf(pages: number): Buffer {
  const kids = Array.from({ length: pages }, (_, i) => `${i + 3} 0 R`).join(" ");
  const objects = [
    "1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj",
    `2 0 obj << /Type /Pages /Kids [${kids}] /Count ${pages} >> endobj`,
    ...Array.from({ length: pages }, (_, i) => `${i + 3} 0 obj << /Type /Page /Parent 2 0 R >> endobj`),
  ];
  return Buffer.from(`%PDF-1.7\n${objects.join("\n")}\n%%EOF`, "latin1");
}

/** ページの木を圧縮した入れ物 (/ObjStm) に入れた PDF。 */
function compressedPdf(pages: number): Buffer {
  const inner = `<< /Type /Pages /Kids [] /Count ${pages} >>`;
  const stream = deflateSync(Buffer.from(inner, "latin1"));
  return Buffer.concat([
    Buffer.from("%PDF-1.7\n5 0 obj << /Type /ObjStm /N 1 /First 0 /Filter /FlateDecode >> stream\n", "latin1"),
    stream,
    Buffer.from("\nendstream endobj\n%%EOF", "latin1"),
  ]);
}

describe("countPdfPages (PDF のページ数を多めに数える)", () => {
  it("ページの木の /Count と /Type /Page の数のうち大きい方", async () => {
    expect(await countPdfPages(pdf(3))).toBe(3);
    expect(await countPdfPages(Buffer.from("%PDF-1.7\n<< /Type /Pages /Count 2 >>\n<< /Type /Page >>\n<< /Type /Page >>\n<< /Type /Page >>", "latin1"))).toBe(3);
  });

  it("圧縮された入れ物の中のページの木も見る。 数えられなければ null", async () => {
    expect(await countPdfPages(compressedPdf(42))).toBe(42);
    expect(await countPdfPages(Buffer.from("%PDF-1.7\nno pages here", "latin1"))).toBeNull();
    // /Pages の節は /Page として数えない。
    expect(await countPdfPages(Buffer.from("<< /Type /Pages /Count 0 >>", "latin1"))).toBeNull();
  });
});

describe("requestEstimateParts (要求本文から見積もりの部品)", () => {
  const pdfBase64 = pdf(7).toString("base64");
  const attachments: ConsultAttachmentPart[] = [
    { kind: "image", name: "a.png", mediaType: "image/png", base64: "QUJD" },
    { kind: "pdf", name: "b.pdf", base64: pdfBase64 },
  ];

  it("Anthropic の画像は 1 枚、 PDF はページ数で数え、 中身の base64 は文として数えない", async () => {
    const body = anthropicRequestBody({
      model: "claude-opus-5-5", effort: "medium", system: "sys",
      messages: [{ role: "user", content: anthropicContentOf({ role: "user", text: "見て", attachments }) as never }],
      ccTools: [], serverTools: { webFetch: false, webFetchAllowedDomains: null },
    });
    const parts = await requestEstimateParts(body);
    expect(parts.filter((p) => p.kind !== "text")).toEqual([{ kind: "image" }, { kind: "pdf", pages: 7 }]);
    const text = parts.find((p) => p.kind === "text");
    expect(text && text.kind === "text" ? text.text : "").not.toContain(pdfBase64);
    expect(requestInputTokensUpperBound(parts)).toBeGreaterThanOrEqual(ESTIMATE_IMAGE_TOKENS + 7 * ESTIMATE_PDF_PAGE_TOKENS);
  });

  it("OpenAI の input_image・input_file (PDF の data URL) も同じに数える", async () => {
    const body = openAiRequestBody({
      model: "gpt-x", effort: "medium", system: "sys", input: [openAiInputOf({ role: "user", text: "見て", attachments })], ccTools: [],
    });
    expect((await requestEstimateParts(body)).filter((p) => p.kind !== "text")).toEqual([{ kind: "image" }, { kind: "pdf", pages: 7 }]);
  });

  it("ページ数の分からない PDF は 100 ページで数え、 入力は文脈の上限を超えない", async () => {
    const parts = await requestEstimateParts({ content: [{ type: "document", source: { type: "base64", media_type: "application/pdf", data: "AAAA" } }] });
    expect(parts[0]).toEqual({ kind: "pdf", pages: null });
    expect(requestInputTokensUpperBound(parts)).toBe(Math.min(CONSULT_CONTEXT_WINDOW_TOKENS, ESTIMATE_PDF_UNKNOWN_PAGES * ESTIMATE_PDF_PAGE_TOKENS + 100));
    const many = await requestEstimateParts({ content: Array.from({ length: 3 }, () => ({ type: "document", source: { type: "base64", media_type: "application/pdf", data: "AAAA" } })) });
    expect(requestInputTokensUpperBound(many)).toBe(CONSULT_CONTEXT_WINDOW_TOKENS);
  });
});
