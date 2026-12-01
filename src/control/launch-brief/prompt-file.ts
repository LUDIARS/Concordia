/**
 * 起動引数で渡す依頼文の一時ファイル。
 *
 * Lictor は登録応答の後にこのファイルを自分のセッションディレクトリへ複製する。
 * 後始末は Cc 側が持つ。 子が登録しないまま残ったものは、 次の書き込み時に古いものから消す。
 *
 * @implements spec/feature/launch-brief-delivery.md §1
 */

import { randomUUID } from "node:crypto";
import { mkdir, readdir, rm, stat, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";

/** 子が登録しないまま残ったファイルを消すまでの時間 (pending spawn の TTL より十分長く)。 */
export const LAUNCH_BRIEF_FILE_STALE_MS = 60 * 60 * 1000;

export interface LaunchBriefFiles {
  /** 本文を新しいファイルへ書き、 絶対 path を返す。 */
  write(text: string): Promise<string>;
  /** 消せなくても投げない (残れば次の掃除で消える)。 */
  remove(path: string): Promise<void>;
}

export function createLaunchBriefFiles(options: {
  directory?: string;
  now?: () => number;
} = {}): LaunchBriefFiles {
  const directory = options.directory ?? join(tmpdir(), "concordia-launch-briefs");
  const now = options.now ?? Date.now;

  const remove = async (path: string): Promise<void> => {
    await rm(path, { force: true }).catch(() => undefined);
  };

  const removeStale = async (): Promise<void> => {
    const names = await readdir(directory).catch(() => [] as string[]);
    for (const name of names) {
      if (!name.endsWith(".md")) continue;
      const path = join(directory, name);
      const info = await stat(path).catch(() => null);
      if (info?.isFile() && now() - info.mtimeMs > LAUNCH_BRIEF_FILE_STALE_MS) await remove(path);
    }
  };

  return {
    async write(text) {
      await mkdir(directory, { recursive: true });
      await removeStale();
      const path = join(directory, `${randomUUID()}.md`);
      await writeFile(path, text, { encoding: "utf8", mode: 0o600 });
      return path;
    },
    remove,
  };
}
