import { mkdir, stat, writeFile } from "node:fs/promises";
import { join } from "node:path";
import { expect, it, vi } from "vitest";
import type { TeamAttachmentFetcher } from "../shared/team-discussion-attachments.js";
import { readDiscordEvaluationImages } from "./discord-evaluation-images.js";

it("reads bytes from the fresh Discord inbox and removes the evaluation directory", async () => {
  let directory: string | undefined;
  const fetch = vi.fn<TeamAttachmentFetcher["fetch"]>(async ({ inboxRoot }) => {
    if (!inboxRoot) throw new Error("missing temporary directory");
    directory = inboxRoot;
    const inbox = join(inboxRoot, "fixture");
    await mkdir(inbox);
    const path = join(inbox, "plan.jpg");
    await writeFile(path, Buffer.from([0xff, 0xd8, 0xff, 0xd9]));
    return { ok: true, attachments: [{ id: "a1", kind: "image", name: "plan.jpg", size: 4, path, url: "https://cdn.discordapp.com/a/plan.jpg" }] };
  });
  const scope = { teamId: "team", channelId: "channel", surfaceId: "surface" };
  const signal = new AbortController().signal;
  const images = await readDiscordEvaluationImages({ fetch })(scope, "message", ["a1"], signal);
  expect(images.get("a1")).toEqual({ mediaType: "image/jpeg", data: "/9j/2Q==" });
  expect(fetch).toHaveBeenCalledExactlyOnceWith(expect.objectContaining({
    teamId: "team", channelId: "channel", messageId: "message", imageIds: ["a1"], signal: expect.any(AbortSignal),
  }));
  expect(directory).toBeDefined();
  await expect(stat(directory!)).rejects.toMatchObject({ code: "ENOENT" });
});
