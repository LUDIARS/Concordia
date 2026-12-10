/**
 * テスト用の偽の KVS (ioredis の形のうち src/kvs/kvs-port.ts が使う所だけ)。
 *
 * - 値は Map に持ち、 TTL は注入した時計で切らす。 送ったコマンドは `commands` に残す (TTL 無しの書き込みが無いかを見る)。
 * - `down = true` にすると、 どのコマンドも失敗する (KVS が落ちたとき)。
 * - publish は同じ偽の KVS から作った購読の接続へ渡す (プロセスをまたぐ中継の確かめに使う)。
 *
 * vi.mock は使わない。 口 (createKvsPort) に依存の注入で渡す。
 */
import { createConcordiaKvs, type ConcordiaKvs, type KvsLog } from "../../src/kvs/concordia-kvs.js";
import { createKvsPort, type KvsClient, type KvsMulti, type KvsSubscriber } from "../../src/kvs/kvs-port.js";

type Stored = { kind: "string"; value: string } | { kind: "hash"; value: Map<string, string> };

interface Entry {
  stored: Stored;
  expiresAt: number | null;
}

export class FakeKvsDown extends Error {
  constructor() {
    super("fake KVS is down");
    this.name = "FakeKvsDown";
  }
}

export class FakeKvs {
  readonly entries = new Map<string, Entry>();
  readonly commands: Array<{ name: string; args: Array<string | number> }> = [];
  readonly published: Array<{ channel: string; message: string }> = [];
  private readonly subscribers = new Set<FakeKvsSubscriber>();
  down = false;
  nowMs: number;

  constructor(nowMs = 1_000_000) {
    this.nowMs = nowMs;
  }

  advance(ms: number): void {
    this.nowMs += ms;
  }

  private live(key: string): Entry | null {
    const entry = this.entries.get(key);
    if (!entry) return null;
    if (entry.expiresAt !== null && entry.expiresAt <= this.nowMs) {
      this.entries.delete(key);
      return null;
    }
    return entry;
  }

  private record(name: string, args: Array<string | number>): void {
    if (this.down) throw new FakeKvsDown();
    this.commands.push({ name, args });
  }

  /** キーの残りの TTL (ms)。 TTL が無ければ -1、 キーが無ければ -2 (Redis の PTTL と同じ)。 */
  pttl(key: string): number {
    const entry = this.live(key);
    if (!entry) return -2;
    return entry.expiresAt === null ? -1 : entry.expiresAt - this.nowMs;
  }

  /** TTL の無いキー (あってはならない)。 */
  keysWithoutTtl(): string[] {
    return [...this.entries.keys()].filter((key) => this.pttl(key) === -1);
  }

  // --- ioredis の形の操作 (同期の実装。 client が Promise に包む) ---

  set(key: string, value: string, options: Array<string | number>): string | null {
    this.record("set", [key, value, ...options]);
    let ttl: number | null = null;
    let nx = false;
    for (let i = 0; i < options.length; i += 1) {
      const option = String(options[i]).toUpperCase();
      if (option === "PX") ttl = Number(options[++i]);
      else if (option === "NX") nx = true;
    }
    if (nx && this.live(key)) return null;
    this.entries.set(key, { stored: { kind: "string", value }, expiresAt: ttl === null ? null : this.nowMs + ttl });
    return "OK";
  }

  get(key: string): string | null {
    this.record("get", [key]);
    const entry = this.live(key);
    if (!entry) return null;
    if (entry.stored.kind !== "string") throw new Error("WRONGTYPE");
    return entry.stored.value;
  }

  del(keys: string[]): number {
    this.record("del", keys);
    let removed = 0;
    for (const key of keys) {
      if (this.live(key)) removed += 1;
      this.entries.delete(key);
    }
    return removed;
  }

  pexpire(key: string, ms: number): number {
    this.record("pexpire", [key, ms]);
    const entry = this.live(key);
    if (!entry) return 0;
    entry.expiresAt = this.nowMs + ms;
    return 1;
  }

  hset(key: string, flat: string[]): number {
    this.record("hset", [key, ...flat]);
    let entry = this.live(key);
    if (!entry) {
      entry = { stored: { kind: "hash", value: new Map() }, expiresAt: null };
      this.entries.set(key, entry);
    }
    if (entry.stored.kind !== "hash") throw new Error("WRONGTYPE");
    let added = 0;
    for (let i = 0; i + 1 < flat.length; i += 2) {
      if (!entry.stored.value.has(flat[i]!)) added += 1;
      entry.stored.value.set(flat[i]!, flat[i + 1]!);
    }
    return added;
  }

  hgetall(key: string): Record<string, string> {
    this.record("hgetall", [key]);
    const entry = this.live(key);
    if (!entry) return {};
    if (entry.stored.kind !== "hash") throw new Error("WRONGTYPE");
    return Object.fromEntries(entry.stored.value);
  }

  incr(key: string): number {
    this.record("incr", [key]);
    const entry = this.live(key);
    const current = entry && entry.stored.kind === "string" ? Number(entry.stored.value) : 0;
    const next = current + 1;
    this.entries.set(key, { stored: { kind: "string", value: String(next) }, expiresAt: entry?.expiresAt ?? null });
    return next;
  }

  publish(channel: string, message: string): number {
    this.record("publish", [channel]);
    this.published.push({ channel, message });
    let delivered = 0;
    for (const subscriber of this.subscribers) delivered += subscriber.deliver(channel, message);
    return delivered;
  }

  /** プロセスの外の誰かが通り道に直に書いたとき (許可リストに合わないメッセージを捨てるかを見る)。 */
  publishRaw(channel: string, message: string): void {
    for (const subscriber of this.subscribers) subscriber.deliver(channel, message);
  }

  /** コマンドの接続を作る。 */
  client(): KvsClient {
    // eslint-disable-next-line @typescript-eslint/no-this-alias
    const kvs = this;
    const wrap = <T>(fn: () => T): Promise<T> => {
      try {
        return Promise.resolve(fn());
      } catch (error) {
        return Promise.reject(error);
      }
    };
    return {
      set: (key, value, ...options) => wrap(() => kvs.set(key, value, options)),
      get: (key) => wrap(() => kvs.get(key)),
      del: (...keys) => wrap(() => kvs.del(keys)),
      pexpire: (key, ms) => wrap(() => kvs.pexpire(key, ms)),
      hgetall: (key) => wrap(() => kvs.hgetall(key)),
      publish: (channel, message) => wrap(() => kvs.publish(channel, message)),
      multi: () => new FakeMulti(kvs),
    };
  }

  /** 購読の接続を作る。 */
  subscriber(): FakeKvsSubscriber {
    const subscriber = new FakeKvsSubscriber(this);
    this.subscribers.add(subscriber);
    return subscriber;
  }
}

class FakeMulti implements KvsMulti {
  private readonly queued: Array<() => unknown> = [];

  constructor(private readonly kvs: FakeKvs) {}

  del(key: string): KvsMulti {
    this.queued.push(() => this.kvs.del([key]));
    return this;
  }

  hset(key: string, ...flat: string[]): KvsMulti {
    this.queued.push(() => this.kvs.hset(key, flat));
    return this;
  }

  incr(key: string): KvsMulti {
    this.queued.push(() => this.kvs.incr(key));
    return this;
  }

  pexpire(key: string, ms: number): KvsMulti {
    this.queued.push(() => this.kvs.pexpire(key, ms));
    return this;
  }

  async exec(): Promise<Array<[Error | null, unknown]> | null> {
    if (this.kvs.down) throw new FakeKvsDown();
    this.kvs.commands.push({ name: "multi", args: [this.queued.length] });
    return this.queued.map((run) => {
      try {
        return [null, run()] as [Error | null, unknown];
      } catch (error) {
        return [error as Error, null] as [Error | null, unknown];
      }
    });
  }
}

export class FakeKvsSubscriber implements KvsSubscriber {
  readonly channels = new Set<string>();
  private readonly listeners: Array<(channel: string, message: string) => void> = [];
  subscribeCalls = 0;

  constructor(private readonly kvs: FakeKvs) {}

  async subscribe(...channels: string[]): Promise<number> {
    this.subscribeCalls += 1;
    if (this.kvs.down) throw new FakeKvsDown();
    for (const channel of channels) this.channels.add(channel);
    return this.channels.size;
  }

  on(event: "message", listener: (channel: string, message: string) => void): this {
    if (event === "message") this.listeners.push(listener);
    return this;
  }

  deliver(channel: string, message: string): number {
    if (!this.channels.has(channel)) return 0;
    for (const listener of this.listeners) listener(channel, message);
    return 1;
  }
}

/** 記録を集める偽のログ。 */
export function recordingKvsLog(): { lines: Array<{ level: "info" | "warn" | "error"; message: string }>; info(m: string): void; warn(m: string): void; error(m: string): void } {
  const lines: Array<{ level: "info" | "warn" | "error"; message: string }> = [];
  return {
    lines,
    info: (message) => lines.push({ level: "info", message }),
    warn: (message) => lines.push({ level: "warn", message }),
    error: (message) => lines.push({ level: "error", message }),
  };
}

/** 偽の KVS の上に、 アプリから見た KVS (失敗を投げない包み) を作る。 */
export function fakeConcordiaKvs(
  fake: FakeKvs,
  options: { subscribe?: boolean; origin?: string; log?: KvsLog } = {},
): ConcordiaKvs {
  const subscriber = options.subscribe ? fake.subscriber() : null;
  const port = createKvsPort({ client: fake.client(), subscriber });
  const kvs = createConcordiaKvs({
    port,
    subscribes: subscriber !== null,
    log: options.log ?? recordingKvsLog(),
    ...(options.origin ? { origin: options.origin } : {}),
  });
  kvs.connectionStatus("client", "ready");
  if (subscriber) kvs.connectionStatus("subscriber", "ready");
  return kvs;
}
