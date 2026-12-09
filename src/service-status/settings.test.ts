import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort, testDiscordConfig } from "../../tests/helpers/db.js";
import { statusServiceKey } from "./policy.js";
import { headquartersStatusSettings, statusSettings } from "./settings.js";
describe("scoped status settings", () => {
  it("fails closed and isolates subsidiaries while sharing the same HQ and bot storage", async () => {
    const db = makeTestDb();
    try {
      const hq = await testDiscordConfig(db); const glab = headquartersStatusSettings(hq, "glab");
      expect(glab.get()).toEqual({ sites: [], services: [] });
      const service = statusServiceKey("peer:glab", "glab");
      await glab.set({ sites: ["peer:glab"], services: [service, service] });
      expect(statusSettings(testDbPort(db), "glab").get()).toEqual({ sites: ["peer:glab"], services: [service] });
      expect(statusSettings(testDbPort(db), "other").get()).toEqual({ sites: [], services: [] });
      await hq.set("sub:glab::service_status_selection", "broken");
      expect(glab.get()).toEqual({ sites: [], services: [] });
    } finally { db.close(); }
  });
});
