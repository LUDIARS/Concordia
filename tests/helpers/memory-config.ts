/**
 * テスト用の、 メモリの中だけの discord_config / slack_config (DB を使わない fake)。
 *
 * 本物 (src/db/discord-repo.ts) と同じく、 読み取りは同期、 書き込みと比較して書く (`compareAndSwap`) は
 * 非同期。 中身は `values` で覗ける。
 */

import type { DiscordConfigOps, DiscordConfigRepo } from "../../src/db/discord-repo.js";

export type MemoryDiscordConfig = DiscordConfigRepo & { readonly values: Map<string, string> };

export function memoryDiscordConfig(
  initial: Map<string, string> | Record<string, string> = {},
): MemoryDiscordConfig {
  const values = initial instanceof Map ? initial : new Map(Object.entries(initial));
  const ops: DiscordConfigOps = {
    get: async (key) => values.get(key) ?? null,
    set: async (key, value) => { values.set(key, value); },
    delete: async (key) => { values.delete(key); },
    compareAndSwap: async (key, expected, value) => {
      if ((values.get(key) ?? null) !== expected) return false;
      if (value === null) values.delete(key);
      else values.set(key, value);
      return true;
    },
  };
  return {
    values,
    get: (key) => values.get(key) ?? null,
    read: ops.get,
    set: ops.set,
    delete: ops.delete,
    compareAndSwap: ops.compareAndSwap,
    all: () => Object.fromEntries(values),
    on: () => ops,
    transaction: (run) => run(ops),
    ready: Promise.resolve(),
  };
}
