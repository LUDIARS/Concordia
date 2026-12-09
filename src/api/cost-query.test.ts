import { afterEach, describe, expect, it, vi } from "vitest";
import { costRouter, type CostApiDeps } from "./cost.js";

const NOW = 1_800_000_000_000;
function router() {
  vi.spyOn(Date, "now").mockReturnValue(NOW);
  const usage = vi.fn(() => []);
  const limits = vi.fn(() => []);
  const recent = vi.fn(() => []);
  const summary = vi.fn(() => []);
  const app = costRouter({
    samples: { listSince: usage },
    limitSamples: { listSince: limits, listLatestByProvider: () => [] },
    oneShots: { listRecent: recent, summarySince: summary },
    readGrokUsage: async () => null,
  } as unknown as CostApiDeps);
  return { app, usage, limits, recent, summary };
}
afterEach(() => vi.restoreAllMocks());

describe("cost query defaults", () => {
  it.each(["", "?since=", "?since=%20", "?since=NaN", "?since=-1", "?since=0.5", "?since=9007199254740992"])("uses route defaults for %s", async (query) => {
    const { app, usage, limits, summary } = router();
    expect((await app.request(`/timeseries${query}`)).status).toBe(200);
    expect((await app.request(`/limit-timeseries${query}`)).status).toBe(200);
    expect((await app.request(`/one-shots${query}`)).status).toBe(200);
    expect(usage).toHaveBeenCalledWith(NOW / 1000 - 86400);
    expect(limits).toHaveBeenCalledWith(NOW / 1000 - 7 * 86400);
    expect(summary).toHaveBeenCalledWith(NOW - 86400000);
  });
  it("keeps explicit since=0 and positive custom bucket and limit", async () => {
    const { app, usage, limits, recent, summary } = router();
    expect((await (await app.request("/timeseries?since=0&bucket=300")).json()).bucketSec).toBe(300);
    await app.request("/limit-timeseries?since=0");
    await app.request("/one-shots?since=0&limit=10");
    expect(usage).toHaveBeenCalledWith(0);
    expect(limits).toHaveBeenCalledWith(0);
    expect(summary).toHaveBeenCalledWith(0);
    expect(recent).toHaveBeenCalledWith(10);
  });
  it.each(["", "0", "0.5", "-1", "Infinity", "%20"])("rejects zero/invalid bucket and limit: %s", async (value) => {
    const { app, recent } = router();
    expect((await (await app.request(`/timeseries?bucket=${value}`)).json()).bucketSec).toBe(600);
    await app.request(`/one-shots?limit=${value}`);
    expect(recent).toHaveBeenCalledWith(100);
  });
});
