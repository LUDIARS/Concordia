import { lookup } from "node:dns/promises";
import type { IncomingMessage } from "node:http";
import { isIP } from "node:net";
import type { LinkRead } from "./evidence-policy.js";
import { extractDiscussionText, linkedDocumentType, LinkedDocumentUnavailable, type DocumentType } from "./linked-document.js";
import { linkHostname, requestPinnedLink, type PinnedLinkRequest } from "./pinned-link-request.js";
import { publicAddress } from "./public-address.js";

const MAX_RESPONSE_BYTES = 4 * 1024 * 1024;
const MAX_HTML_BYTES = 512 * 1024;
const MAX_REDIRECTS = 3;
const MAX_TEXT = 8_000;
const REDIRECTS = new Set([301, 302, 303, 307, 308]);

class LinkUnavailable extends Error {}

interface LinkReaderPorts {
  lookup?: (hostname: string) => Promise<readonly { address: string }[]>;
  request?: PinnedLinkRequest;
  extract?: (type: DocumentType, bytes: Buffer, url: URL, signal: AbortSignal) => Promise<string>;
  timeoutMs?: number;
  maxBytes?: number;
}

export function createDiscussionLinkReader(ports: LinkReaderPorts = {}): (target: string, signal: AbortSignal) => Promise<LinkRead> {
  const resolve = ports.lookup ?? ((hostname: string) => lookup(hostname.replace(/\.?$/, "."), { all: true }));
  const request = ports.request ?? requestPinnedLink;

  return async (target, ownerSignal) => {
    const timeout = AbortSignal.timeout(ports.timeoutMs ?? 6_000);
    const signal = AbortSignal.any([timeout, ownerSignal]);
    try {
      let url = new URL(target);
      for (let redirect = 0; redirect <= MAX_REDIRECTS; redirect++) {
        validateUrl(url);
        const host = linkHostname(url);
        const addresses = isIP(host) ? [{ address: host }] : await waitForLookup(resolve, host, signal);
        const selected = addresses[0];
        if (!selected || addresses.some(({ address }) => !publicAddress(address))) {
          throw new LinkUnavailable("公開アドレスへの接続に限定されています");
        }
        if (isAuthenticationUrl(url)) throw new LinkUnavailable("認証または共有権限が必要です");

        signal.throwIfAborted();
        const response = await request(url, selected.address, signal);
        let payload: { type: DocumentType; bytes: Buffer };
        try {
          const status = response.statusCode ?? 0;
          if (REDIRECTS.has(status)) {
            if (!response.headers.location || redirect === MAX_REDIRECTS) {
              throw new LinkUnavailable("リダイレクト先を確認できません");
            }
            url = new URL(response.headers.location, url);
            continue;
          }
          payload = await readPayload(response, status, ports.maxBytes ?? MAX_RESPONSE_BYTES);
        } finally {
          response.destroy();
        }
        signal.throwIfAborted();
        const text = (ports.extract
          ? await ports.extract(payload.type, payload.bytes, url, signal)
          : await extractDiscussionText(payload.type, payload.bytes, url, signal)).trim();
        signal.throwIfAborted();
        if (!text) throw new LinkUnavailable("本文を抽出できませんでした");
        return { status: "read", text: text.length > MAX_TEXT ? text.slice(0, MAX_TEXT) + "\n（以降は省略）" : text };
      }
      throw new LinkUnavailable("リダイレクト回数の上限を超えました");
    } catch (error) {
      ownerSignal.throwIfAborted();
      const reason = timeout.aborted ? "取得時間の上限を超えました"
        : error instanceof LinkUnavailable || error instanceof LinkedDocumentUnavailable
          ? error.message : "リンク先の取得または本文抽出に失敗しました";
      return { status: "unverified", reason };
    }
  };
}

function validateUrl(url: URL): void {
  if (!["https:", "http:"].includes(url.protocol) || url.port || url.username || url.password || url.href.length > 2048) {
    throw new LinkUnavailable("取得に対応していない URL です");
  }
  const host = linkHostname(url).replace(/\.$/, "").toLowerCase();
  if (host === "localhost" || host.endsWith(".localhost") || host.endsWith(".local") || (!host.includes(".") && !isIP(host))) {
    throw new LinkUnavailable("公開アドレスへの接続に限定されています");
  }
}

function isAuthenticationUrl(url: URL): boolean {
  const host = url.hostname.toLowerCase().replace(/\.$/, "");
  return ["login.microsoftonline.com", "login.live.com", "accounts.google.com"].includes(host)
    || /\/(?:login|log-in|signin|sign-in)(?:\/|$)/i.test(url.pathname);
}

async function readPayload(response: IncomingMessage, status: number, maxBytes: number): Promise<{ type: DocumentType; bytes: Buffer }> {
  if (status === 401 || status === 403 || response.headers["www-authenticate"]) {
    throw new LinkUnavailable("認証または共有権限が必要です");
  }
  if (status !== 200) throw new LinkUnavailable(`リンク先を取得できませんでした（HTTP ${status}）`);
  const encoding = response.headers["content-encoding"];
  const type = linkedDocumentType(response.headers["content-type"]);
  if (!type || (encoding && encoding.toLowerCase() !== "identity")) {
    throw new LinkUnavailable("対応していない文書形式または転送方式です");
  }
  const limit = type === "html" ? Math.min(maxBytes, MAX_HTML_BYTES) : maxBytes;
  if (Number(response.headers["content-length"]) > limit) throw new LinkUnavailable("資料のサイズ上限を超えました");
  const chunks: Buffer[] = [];
  let size = 0;
  for await (const chunk of response) {
    const bytes = Buffer.isBuffer(chunk) ? chunk : Buffer.from(chunk);
    size += bytes.length;
    if (size > limit) throw new LinkUnavailable("資料のサイズ上限を超えました");
    chunks.push(bytes);
  }
  return { type, bytes: Buffer.concat(chunks, size) };
}

function waitForLookup(
  resolve: NonNullable<LinkReaderPorts["lookup"]>, host: string, signal: AbortSignal,
): ReturnType<NonNullable<LinkReaderPorts["lookup"]>> {
  signal.throwIfAborted();
  return new Promise((done, reject) => {
    const abort = () => {
      signal.removeEventListener("abort", abort);
      reject(signal.reason);
    };
    signal.addEventListener("abort", abort, { once: true });
    void Promise.resolve().then(() => resolve(host)).then(done, reject)
      .finally(() => signal.removeEventListener("abort", abort));
  });
}
