import { createHash } from "node:crypto";
import { mkdir, mkdtemp, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { dispatchWorkPost, dispatchWorkMerge } from "./project-work-dispatch.js";
import { isWorkPostChannel } from "./project-work-actions.js";

let dir: string;
const actor = async () => ({ role: "staff" as const, discordRoles: ["9"] });
const post = { guild: "1", channel: "2", id: "42", text: "task new task", revision: 100 };
const absent = { results: [], has_more: false };
const present = { results: [{ id: "page" }], has_more: false };
beforeEach(async () => {
  dir = await mkdtemp(join(tmpdir(), "cc-work-"));
  const path = join(dir, "config.json");
  await writeFile(path, JSON.stringify([{ repository: "example/game", base: "main", bindings: [
    { action: "task", guild: "1", channel: "2", prefix: "task ", discordRoles: ["9"], minimumRole: "staff", dataSource: "00000000-0000-4000-8000-000000000001", initial: "open", done: "done" },
    { action: "proposal", guild: "1", channel: "2", prefix: "proposal ", discordRoles: ["9"], minimumRole: "staff", dataSource: "00000000-0000-4000-8000-000000000002", initial: "draft" },
  ] }]));
  vi.stubEnv("CC_PROJECT_WORK_ACTIONS", path);
  vi.stubEnv("CC_NOTION_TOKEN_EXAMPLE_GAME", "test");
});
afterEach(async () => {
  vi.unstubAllGlobals();
  vi.unstubAllEnvs();
  await rm(dir, { recursive: true, force: true });
});
it("creates once, edits without resetting status, and finishes the referenced page", async () => {
  const edited = { ...post, text: "task edited", revision: 200 };
  // 応答は URL で決める (検索は 1 回目だけ無し、 書き込みは空)。 1 本の列を呼ばれた順に取り出す形だと、 並行する 2 回の
  // 呼び出しの順番が揺れたり、 isolate: false の全体実行で余分な fetch が入ったりすると列がずれ、 尽きた列で
  // Response.json(undefined) が "Value is not JSON serializable" を投げていた (Revisor の分割実行で発生、 単独では通る)。
  const queries = [absent];
  const request = vi.fn(async (url: string, _init: RequestInit) =>
    Response.json(url.endsWith("/query") ? (queries.shift() ?? present) : {}));
  vi.stubGlobal("fetch", request);
  await Promise.all([dispatchWorkPost(post, actor), dispatchWorkPost(edited, actor)]);
  await dispatchWorkPost(edited, actor);
  await dispatchWorkPost(post, actor);
  await dispatchWorkPost({ ...edited, text: "proposal changed type", revision: 300 }, actor);
  await dispatchWorkMerge("example/game", "main", "cc-task-42");
  const writes = request.mock.calls.filter(([url]) => url.includes("/pages"));
  expect(writes.map(([, init]) => init.method)).toEqual(["POST", "PATCH", "PATCH"]);
  expect(JSON.parse(String(writes[1]![1].body)).properties.Request.rich_text[0].text.content).toBe("edited");
  expect(JSON.parse(String(writes[1]![1].body)).properties.Status).toBeUndefined();
  expect(JSON.parse(String(writes[2]![1].body)).properties.Status.status.name).toBe("done");
});
it("holds an uncertain creation and retries its latest edit against the reconciled page", async () => {
  let visible = false;
  const request = vi.fn(async (url: string, _init: RequestInit) => {
    if (url.endsWith("/pages")) throw new Error("response lost");
    return Response.json(url.endsWith("/query") ? (visible ? present : absent) : {});
  });
  vi.stubGlobal("fetch", request);
  await expect(dispatchWorkPost(post, actor)).rejects.toThrow("response lost");
  await expect(dispatchWorkPost(post, actor)).rejects.toThrow("reconcile by Source");
  visible = true;
  await dispatchWorkPost({ ...post, text: "task now visible", revision: 200 }, actor);
  await dispatchWorkPost(post, actor);
  expect(request.mock.calls.filter(([url]) => url.endsWith("/pages"))).toHaveLength(1);
  expect(request.mock.calls.filter(([, init]) => init.method === "PATCH")).toHaveLength(1);
});

it("upgrades a legacy receipt after finding the source page", async () => {
  const source = "https://discord.com/channels/1/2/42";
  const receipts = join(dir, "config.json.receipts");
  await mkdir(receipts);
  await writeFile(join(receipts, createHash("sha256").update(source).digest("hex")), source);
  const request = vi.fn(async (url: string, _init: RequestInit) =>
    Response.json(url.endsWith("/query") ? present : {}));
  vi.stubGlobal("fetch", request);
  await dispatchWorkPost(post, actor);
  await dispatchWorkPost(post, actor);
  expect(request.mock.calls.map(([, init]) => init.method)).toEqual(["POST", "PATCH"]);
});

it("routes a configured channel independently and leaves a proposal open after a matching merge", async () => {
  expect(await isWorkPostChannel("1", "2")).toBe(true);
  expect(await isWorkPostChannel("3", "2")).toBe(false);
  const request = vi.fn(async (url: string, _init: RequestInit) =>
    Response.json(url.endsWith("/query") ? absent : {}));
  vi.stubGlobal("fetch", request);
  await dispatchWorkPost({ ...post, text: "proposal design" }, actor);
  await dispatchWorkMerge("example/game", "main", "cc-task-42");
  expect(request.mock.calls).toHaveLength(2);
  expect(request.mock.calls[0]![0]).toContain("00000000-0000-4000-8000-000000000002");
  expect(JSON.parse(String(request.mock.calls[1]![1].body)).properties.Status.status.name).toBe("draft");
});

it("requires both a registered employee and a permitted live Discord role before any Notion request", async () => {
  const request = vi.fn();
  vi.stubGlobal("fetch", request);
  await dispatchWorkPost(post, async () => ({ role: null, discordRoles: ["9"] }));
  await dispatchWorkPost(post, async () => ({ role: "executive", discordRoles: [] }));
  expect(request).not.toHaveBeenCalled();
});
