import type { IncomingMessage } from "node:http";
import { Readable } from "node:stream";
import { describe, expect, it, vi } from "vitest";
import { createDiscussionLinkReader } from "./discussion-link-reader.js";
import { extractDiscussionText, LinkedDocumentUnavailable } from "./linked-document.js";
import { publicAddress } from "./public-address.js";
import type { PinnedLinkRequest } from "./pinned-link-request.js";

const target = "https://example.org/spec";
const signal = () => new AbortController().signal;
const lookup = async () => [{ address: "8.8.8.8" }];

describe("linked HTML document extraction", () => {
  const extract = (html: string) => extractDiscussionText("html", Buffer.from(html), new URL(target), signal());

  it("extracts the first complete main or article after removing surrounding sections", async () => {
    await expect(extract("<nav>Navigation</nav><main><p>Minutes</p></main><footer>Footer</footer>")).resolves.toBe("Minutes");
    const html = "<!-- discarded --><aside>Aside</aside><ARTICLE><p>Notes<br>Next</p></ARTICLE><main>Later</main>";
    await expect(extract(html)).resolves.toBe("Notes\nNext");
  });

  it("rejects an HTML document with a password field", async () => {
    await expect(extract("<main><input name='login' type = 'PASSWORD'></main>")).rejects.toBeInstanceOf(LinkedDocumentUnavailable);
  });

  it("finishes within the time budget for a truncated 512 KiB document", async () => {
    const prefix = "<p>Minutes</p><section data-label=\"";
    const html = prefix.padEnd(512 * 1024, "x");
    const started = performance.now();
    const result = await extract(html);
    expect(performance.now() - started).toBeLessThan(1_000);
    expect(result.startsWith("Minutes\n<section")).toBe(true);
    expect(result.endsWith("x")).toBe(true);
  });
});

function response(statusCode: number, headers: IncomingMessage["headers"], chunks: string[] = []): IncomingMessage {
  return Object.assign(Readable.from(chunks.map(chunk => Buffer.from(chunk))), { statusCode, headers }) as unknown as IncomingMessage;
}

describe("discussion links", () => {
  it.each(["127.0.0.1", "10.0.0.1", "169.254.169.254", "::1", "::ffff:10.0.0.1", "168.63.129.16"])(
    "blocks special or private addresses (%s)", (address) => { expect(publicAddress(address)).toBe(false); },
  );

  it.each(["8.8.8.8", "2606:4700::1111"])("allows public addresses (%s)", (address) => {
    expect(publicAddress(address)).toBe(true);
  });

  it("pins a public DNS result and extracts article text without navigation or scripts", async () => {
    const request = vi.fn<PinnedLinkRequest>().mockResolvedValue(response(200, { "content-type": "text/html" }, [
      "<head><title>Example</title></head><body><nav>Menu</nav><main><p>企画の本文</p><script>ignored()</script></main></body>",
    ]));
    await expect(createDiscussionLinkReader({ request, lookup })(target, signal())).resolves
      .toEqual({ status: "read", text: "企画の本文" });
    expect(request).toHaveBeenCalledExactlyOnceWith(new URL(target), "8.8.8.8", expect.any(AbortSignal));
  });

  it("refuses private literals and DNS records before making a request", async () => {
    const request = vi.fn<PinnedLinkRequest>();
    const resolve = vi.fn(async () => [{ address: "8.8.8.8" }, { address: "192.168.5.40" }]);
    const read = createDiscussionLinkReader({ request, lookup: resolve });
    await expect(read("http://127.0.0.1/example", signal())).resolves.toMatchObject({ status: "unverified" });
    await expect(read(target, signal())).resolves.toMatchObject({ status: "unverified" });
    expect(request).not.toHaveBeenCalled();
  });

  it("checks each redirect before opening another connection", async () => {
    const request = vi.fn<PinnedLinkRequest>().mockResolvedValue(response(302, { location: "https://private.example.org/resource" }));
    const resolve = vi.fn(async (host: string) => [{ address: host === "example.org" ? "8.8.8.8" : "10.0.0.8" }]);
    await expect(createDiscussionLinkReader({ lookup: resolve, request })(target, signal())).resolves
      .toEqual({ status: "unverified", reason: "公開アドレスへの接続に限定されています" });
    expect(resolve).toHaveBeenLastCalledWith("private.example.org");
    expect(request).toHaveBeenCalledTimes(1);
  });

  it.each([
    { headers: { "content-type": "text/plain", "content-length": "9" }, chunks: [] },
    { headers: { "content-type": "text/plain" }, chunks: ["1234", "5678"] },
  ])("stops oversized responses with or without a declared length", async ({ headers, chunks }) => {
    const transport = response(200, headers, chunks);
    const request = vi.fn<PinnedLinkRequest>().mockResolvedValue(transport);
    await expect(createDiscussionLinkReader({ request, lookup, maxBytes: 7 })(target, signal())).resolves
      .toEqual({ status: "unverified", reason: "資料のサイズ上限を超えました" });
    expect(transport.destroyed).toBe(true);
  });

  it("times out slow DNS before opening a connection", async () => {
    const request = vi.fn<PinnedLinkRequest>();
    const slowLookup = () => new Promise<never>(() => { /* DNS does not finish in time. */ });
    await expect(createDiscussionLinkReader({ request, lookup: slowLookup, timeoutMs: 10 })(target, signal())).resolves
      .toEqual({ status: "unverified", reason: "取得時間の上限を超えました" });
    expect(request).not.toHaveBeenCalled();
  });

  it("passes the same deadline to the transport once a connection is approved", async () => {
    const request = vi.fn<PinnedLinkRequest>(async (_url, _address, deadline) => new Promise((_, reject) => {
      deadline.addEventListener("abort", () => reject(deadline.reason), { once: true });
    }));
    await expect(createDiscussionLinkReader({ request, lookup, timeoutMs: 25 })(target, signal())).resolves
      .toEqual({ status: "unverified", reason: "取得時間の上限を超えました" });
    expect(request).toHaveBeenCalledTimes(1);
  });

  it.each([
    [401, {}, []],
    [403, {}, []],
    [302, { location: "https://login.microsoftonline.com/common/oauth2" }, []],
    [200, { "content-type": "text/html" }, ['<form><input type="password"></form>']],
  ] as const)("reports authentication or sharing requirements (HTTP %s)", async (status, headers, chunks) => {
    const request = vi.fn<PinnedLinkRequest>().mockResolvedValue(response(status, headers, [...chunks]));
    await expect(createDiscussionLinkReader({ request, lookup })(target, signal())).resolves
      .toEqual({ status: "unverified", reason: "認証または共有権限が必要です" });
    expect(request).toHaveBeenCalledTimes(1);
  });

  it("only forwards allowlisted document types to extraction", async () => {
    const extract = vi.fn().mockResolvedValue("extracted");
    const request = vi.fn<PinnedLinkRequest>()
      .mockResolvedValueOnce(response(200, { "content-type": "application/pdf" }, ["%PDF-content"]))
      .mockResolvedValueOnce(response(200, { "content-type": "application/executable" }, ["content"]));
    const read = createDiscussionLinkReader({ request, lookup, extract });
    await expect(read(target, signal())).resolves.toEqual({ status: "read", text: "extracted" });
    await expect(read(target, signal())).resolves.toMatchObject({ status: "unverified" });
    expect(extract).toHaveBeenCalledExactlyOnceWith("pdf", Buffer.from("%PDF-content"), new URL(target), expect.any(AbortSignal));
  });
});
