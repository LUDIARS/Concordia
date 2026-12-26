import { afterEach, describe, expect, it, vi } from "vitest";

const SCRIPT = import.meta.url.replace(/src\/lib\/[^/]+$/, "public/sw.js");
let loads = 0;
afterEach(() => vi.unstubAllGlobals());

/** public/sw.js を偽の Service Worker の中で動かす。 */
async function worker(tabs: { url: string; visibilityState?: string; navigable?: boolean }[]) {
  const handlers = new Map<string, (event: unknown) => void>();
  const shown: { title: string; options: { data: Record<string, unknown> } }[] = [];
  const opened: string[] = [];
  const clientList = tabs.map((tab) => ({
    ...tab,
    focus: vi.fn(async () => undefined),
    navigate: vi.fn(async () => { if (tab.navigable === false) throw new TypeError("not controlled"); }),
  }));
  const self = {
    addEventListener: (type: string, handler: (event: unknown) => void) => handlers.set(type, handler),
    registration: { showNotification: async (title: string, options: { data: Record<string, unknown> }) => { shown.push({ title, options }); } },
  };
  const clients = { matchAll: async () => clientList, openWindow: async (path: string) => { opened.push(path); } };
  vi.stubGlobal("self", self);
  vi.stubGlobal("clients", clients);
  // 読み込むたびに登録し直すように、毎回違う印を付ける
  await import(/* @vite-ignore */ `${SCRIPT}?${++loads}`);
  const fire = async (type: string, event: Record<string, unknown>) => {
    let pending: Promise<unknown> = Promise.resolve();
    handlers.get(type)?.({ ...event, waitUntil: (work: Promise<unknown>) => { pending = work; } });
    await pending;
  };
  return { fire, shown, opened, clientList };
}
const click = (data: Record<string, unknown>) => ({ notification: { close: () => undefined, data } });

describe("service worker", () => {
  it("keeps the card id on the notification and opens that card on the control page", async () => {
    const w = await worker([{ url: "http://cc/sessions" }]);
    await w.fire("push", { data: { json: () => ({ title: "管制カード", body: "b", tag: "control-card:c/1", cardId: "c/1" }) } });
    expect(w.shown[0]?.options.data).toEqual({ sessionId: "", cardId: "c/1" });
    await w.fire("notificationclick", click(w.shown[0]!.options.data));
    expect(w.opened).toEqual(["/control?card=c%2F1"]);
  });

  it("moves an open control tab, and opens a new one when the tab cannot be moved", async () => {
    const movable = await worker([{ url: "http://cc/control?card=old" }]);
    await movable.fire("notificationclick", click({ cardId: "c1" }));
    expect(movable.clientList[0]?.navigate).toHaveBeenCalledWith("/control?card=c1");
    expect(movable.clientList[0]?.focus).toHaveBeenCalled();
    expect(movable.opened).toEqual([]);
    const fixed = await worker([{ url: "http://cc/control", navigable: false }]);
    await fixed.fire("notificationclick", click({ cardId: "c1" }));
    expect(fixed.opened).toEqual(["/control?card=c1"]);
  });

  it("still opens sessions as before", async () => {
    const w = await worker([]);
    await w.fire("notificationclick", click({ sessionId: "s 1" }));
    await w.fire("notificationclick", click({}));
    expect(w.opened).toEqual(["/sessions/s%201", "/sessions"]);
  });
});
