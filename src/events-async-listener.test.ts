import { describe, expect, it } from "vitest";

import { eventBus, type ConcordiaEvent } from "./events.js";

const event: ConcordiaEvent = { type: "report.generated", session_id: "s-async-listener", ts: 1 };

describe("event bus with asynchronous listeners", () => {
  it("keeps delivering to later listeners and contains a listener's rejected promise", async () => {
    const unhandled: unknown[] = [];
    const onUnhandled = (reason: unknown) => { unhandled.push(reason); };
    process.on("unhandledRejection", onUnhandled);
    const seen: string[] = [];
    const stops = [
      eventBus.subscribe(async () => {
        seen.push("failing");
        await Promise.resolve();
        throw new Error("listener failed after a DB read");
      }),
      eventBus.subscribe(() => { seen.push("sync"); }),
    ];
    try {
      eventBus.emit(event);
      expect(seen).toEqual(["failing", "sync"]);
      // reject が未処理のまま残らないこと (残ると本番ではプロセスごと落ちうる)。
      await new Promise((resolve) => setImmediate(resolve));
      await new Promise((resolve) => setImmediate(resolve));
      expect(unhandled).toEqual([]);
    } finally {
      for (const stop of stops) stop();
      process.off("unhandledRejection", onUnhandled);
    }
  });
});
