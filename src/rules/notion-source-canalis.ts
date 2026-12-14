/** Browser-rendered Notion reading. Canalis owns rendering; this adapter owns the Cc page contract. */
import { createHash } from "node:crypto";
import { CanalisNotInstalled, canalisExecutable, parseJsonLines, runCanalis, withConfigFile } from "./canalis-cli.js";
import { normalizeNotionId } from "./notion-map-rules.js";
import { NotionSourceUnavailable, type NotionPageRef, type NotionPageSource } from "./notion-source-types.js";

export interface CanalisPageFetcher {
  fetch(url: string, options: CanalisFetchOptions): Promise<{
    url: string; title: string; markdown: string; raw: { links?: string[] };
  }>;
  close(): Promise<void>;
}

export interface CanalisFetchOptions { timeout: number; scrollDelay: number; maxScrolls: number; strictScroll: boolean }

/** Upper bound for one page: page load plus every scroll step, with headroom for browser start-up. */
function processTimeoutMs(options: CanalisFetchOptions): number {
  return options.timeout + options.maxScrolls * options.scrollDelay + 60_000;
}

/** One `canalis crawl notion-public` process per page; each process starts and closes its own browser. */
export function createCanalisCliFetcher(bin: string, run: typeof runCanalis = runCanalis): CanalisPageFetcher {
  return {
    async fetch(url, options) {
      const stdout = await withConfigFile({ url, options }, (config) =>
        run(bin, ["crawl", "notion-public", "--config", config], { timeoutMs: processTimeoutMs(options) }));
      const [record] = parseJsonLines(stdout) as Array<{ title?: unknown; text?: unknown; raw?: { links?: unknown } }>;
      if (!record) throw new Error("Canalis returned no record");
      const links = Array.isArray(record.raw?.links) ? record.raw.links.filter((link): link is string => typeof link === "string") : [];
      return {
        url,
        title: typeof record.title === "string" ? record.title : "",
        markdown: typeof record.text === "string" ? record.text : "",
        raw: { links },
      };
    },
    async close() { /* the browser lives only for the duration of each process */ },
  };
}

/** The pinned executable is installed by bootstrap from the sha256-verified Canalis Release asset. */
export async function loadCanalisFetcher(): Promise<CanalisPageFetcher> {
  try {
    return createCanalisCliFetcher(await canalisExecutable());
  } catch {
    throw new NotionSourceUnavailable("Canalis executable is not installed; run the documented bootstrap before refreshing Notion");
  }
}

/** Fingerprint BEFORE clipping: changes beyond the prompt/storage limit must invalidate summaries. */
export function canalisPageFingerprint(title: string, markdown: string, links: readonly string[]): string {
  return "canalis-v1:" + createHash("sha256").update(JSON.stringify([
    title, markdown.replace(/\r\n/g, "\n"), [...new Set(links)].sort(),
  ]), "utf8").digest("hex");
}

export function canalisPageUrl(ref: NotionPageRef): string {
  if (ref.url) {
    const url = new URL(ref.url);
    if (url.protocol !== "https:" || !/(^|\.)notion\.(site|so|com)$/i.test(url.hostname)
      || url.username || url.password || (url.port && url.port !== "443")
      || normalizeNotionId(url.href) !== ref.id) throw new Error("Invalid Notion page URL");
    return url.href;
  }
  if (!/^[a-f0-9]{32}$/i.test(ref.id)) throw new Error("Invalid Notion page ID");
  return `https://www.notion.so/${ref.id}`;
}

export function createCanalisNotionSource(deps: {
  createFetcher?: () => Promise<CanalisPageFetcher>;
  fallback?: NotionPageSource;
  log?: { warn(message: string): void };
} = {}): NotionPageSource {
  let fetcher: CanalisPageFetcher | null = null;
  const unavailable = async (ref: NotionPageRef, limits: Parameters<NotionPageSource["fetchPage"]>[1]) => {
    if (!deps.fallback) throw new NotionSourceUnavailable("Canalis could not read the Notion body; previous content is retained");
    deps.log?.warn(`Canalis could not read Notion page ${ref.id}; using the existing MCP retrieval route`);
    return deps.fallback.fetchPage(ref, limits);
  };
  return {
    preserveRootOnFailure: true,
    async fetchPage(ref, limits) {
      const url = canalisPageUrl(ref);
      fetcher ??= await (deps.createFetcher ?? loadCanalisFetcher)();
      // Missing dependencies are configuration errors; inaccessible public content is capability loss.
      let page: Awaited<ReturnType<CanalisPageFetcher["fetch"]>>;
      try {
        // strictScroll: hitting the scroll limit is a failure, never a truncated full-text fingerprint.
        page = await fetcher.fetch(url, { timeout: 30_000, scrollDelay: 800, maxScrolls: 100, strictScroll: true });
      } catch (error) {
        if (error instanceof CanalisNotInstalled || /CANALIS_BROWSER|Edge \/ Chrome/i.test(String(error))) {
          throw new NotionSourceUnavailable("Canalis browser setup failed; install Microsoft Edge or Google Chrome (or set CANALIS_BROWSER) before refreshing Notion");
        }
        return unavailable(ref, limits);
      }
      // Empty output is never cached as unchanged, including login/challenge/failed rendering.
      if (!page.markdown.trim()) return unavailable(ref, limits);
      const links = [...new Set(page.raw.links ?? [])];
      const children: NotionPageRef[] = links.flatMap((link) => {
        const id = normalizeNotionId(link);
        if (!id || id === ref.id) return [];
        const child = { id, url: link };
        // Do not follow arbitrary links from imported documents.
        try { canalisPageUrl(child); } catch { return []; }
        return [child];
      });
      return {
        id: ref.id, title: page.title || ref.title || "(untitled)", url,
        lastEditedMs: null,
        contentFingerprint: canalisPageFingerprint(page.title, page.markdown, links),
        // The full rendered body is hashed; only the excerpt enters the knowledge store.
        text: Buffer.from(page.markdown, "utf8").subarray(0, limits.pageTextBytes).toString("utf8").replace(/�+$/, ""),
        children: children.slice(0, limits.maxChildren), links: children.map((child) => child.id), via: "public",
      };
    },
    async close() {
      const owned = fetcher;
      fetcher = null;
      await owned?.close();
    },
  };
}
