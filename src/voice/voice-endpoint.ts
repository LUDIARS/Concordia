export function voiceEndpoint(base: string | undefined, endpoint: string): URL | null {
  if (!base) return null;
  try {
    const url = new URL(base);
    if (!["http:", "https:"].includes(url.protocol) || url.username || url.password || url.search || url.hash) return null;
    url.pathname = `${url.pathname.replace(/\/$/u, "")}/${endpoint}`;
    return url;
  } catch {
    return null; // The runtime reports this endpoint as unavailable.
  }
}

export async function voiceProbe(endpoint: URL | null, fetcher: typeof fetch): Promise<boolean> {
  if (!endpoint) return false;
  try {
    const response = await fetcher(endpoint, { redirect: "error", signal: AbortSignal.timeout(2500) });
    await response.body?.cancel();
    return response.ok;
  } catch {
    return false; // Probes expose availability without upstream details.
  }
}
