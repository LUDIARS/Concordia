import { get as getHttp, type IncomingMessage } from "node:http";
import { get as getHttps } from "node:https";
import { isIP } from "node:net";
import { checkServerIdentity } from "node:tls";

export type PinnedLinkRequest = (url: URL, address: string, signal: AbortSignal) => Promise<IncomingMessage>;

export const requestPinnedLink: PinnedLinkRequest = (url, address, signal) => new Promise((resolve, reject) => {
  const https = url.protocol === "https:";
  const hostname = linkHostname(url);
  const get = https ? getHttps : getHttp;
  // Connecting to the checked address directly avoids a second DNS lookup while retaining
  // the original Host, SNI and certificate identity.
  const request = get({
    hostname: address,
    port: https ? 443 : 80,
    path: url.pathname + url.search,
    headers: { host: url.host, "accept-encoding": "identity" },
    ...(https ? {
      servername: isIP(hostname) ? "" : hostname,
      checkServerIdentity: (_host: string, cert: Parameters<typeof checkServerIdentity>[1]) => checkServerIdentity(hostname, cert),
      rejectUnauthorized: true,
    } : {}),
    signal,
    agent: false,
  }, resolve);
  request.on("error", reject);
});

export function linkHostname(url: URL): string {
  return url.hostname.replace(/^\[|\]$/g, "");
}
