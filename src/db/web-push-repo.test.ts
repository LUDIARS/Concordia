import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { WebPushRepo } from "./web-push-repo.js";

const SUBSCRIPTION = {
  endpoint: "https://push.example.test/subscription",
  client_id: "browser-client",
  p256dh: "public-key",
  auth: "auth-key",
};

describe("WebPushRepo", () => {
  it("resets the consecutive failure counter after a successful delivery", async () => {
    const repo = new WebPushRepo(testDbPort(makeTestDb()));
    await repo.upsert(SUBSCRIPTION, 1);
    await repo.recordFailure(SUBSCRIPTION.endpoint, 2);
    await repo.recordFailure(SUBSCRIPTION.endpoint, 3);
    expect((await repo.listActive())[0]?.fail_count).toBe(2);

    await repo.recordSuccess(SUBSCRIPTION.endpoint);
    expect((await repo.listActive())[0]?.fail_count).toBe(0);
  });

  it("disables a subscription after five consecutive failures", async () => {
    const repo = new WebPushRepo(testDbPort(makeTestDb()));
    await repo.upsert(SUBSCRIPTION, 1);
    for (let attempt = 0; attempt < 5; attempt += 1) {
      await repo.recordFailure(SUBSCRIPTION.endpoint, attempt + 2);
    }
    expect(await repo.listActive()).toEqual([]);
  });
});
