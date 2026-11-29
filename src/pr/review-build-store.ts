import { mkdir, readFile, readdir, rename, writeFile } from "node:fs/promises";
import { join } from "node:path";
import { z } from "zod";

const runId = /^cc-[a-f0-9]{40}$/;
const pending = z.object({
  requestId: z.string().regex(/^[A-Za-z0-9_-][A-Za-z0-9._-]{0,119}$/),
  expiresAt: z.string().datetime(),
  sessionId: z.string().nullable(),
  number: z.number().int().positive(),
  headSha: z.string().regex(/^[a-f0-9]{40}$/),
  os: z.enum(["macos", "linux"]),
});

export type PendingReviewBuild = z.infer<typeof pending>;

/** Keeps the once-only claim after completion. Only exported requests are reconciled. */
export function reviewBuildStore(exchange: string) {
  const root = join(exchange, "concordia-dispatch");
  const queue = join(root, "pending");
  const queued = (id: string) => join(queue, id + ".json");
  const absent = (error: unknown) => (error as NodeJS.ErrnoException).code === "ENOENT";
  return {
    async claim(id: string): Promise<boolean> {
      if (!runId.test(id)) throw new Error("review_build_invalid_run_id");
      await mkdir(root, { recursive: true, mode: 0o700 });
      try {
        await mkdir(join(root, id), { mode: 0o700 });
        return true;
      } catch (error) {
        if ((error as NodeJS.ErrnoException).code === "EEXIST") return false;
        throw error;
      }
    },
    async record(id: string, build: PendingReviewBuild): Promise<void> {
      const temp = join(root, id, "pending.tmp");
      await mkdir(queue, { recursive: true, mode: 0o700 });
      await writeFile(temp, JSON.stringify(pending.parse(build)), { flag: "wx", mode: 0o600 });
      await rename(temp, queued(id));
    },
    async list(): Promise<string[]> {
      try {
        return (await readdir(queue, { withFileTypes: true })).filter(entry => entry.isFile() && entry.name.endsWith(".json"))
          .map(entry => entry.name.slice(0, -5)).filter(id => runId.test(id));
      } catch (error) {
        if (absent(error)) return [];
        throw error;
      }
    },
    async read(id: string): Promise<PendingReviewBuild | null> {
      try {
        return pending.parse(JSON.parse(await readFile(queued(id), "utf8")));
      } catch (error) {
        if (absent(error)) return null;
        throw error;
      }
    },
    async finish(id: string): Promise<void> {
      await rename(queued(id), join(root, id, "finished.json"));
    },
  };
}
