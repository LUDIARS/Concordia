/**
 * Concordia から KVS へ触る唯一の口 (spec/feature/kvs-signals.md の SPEC-CC-KVS-PORT)。
 *
 * - キーと通り道は必ず接頭辞の下に置く。 本番は `concordia:`、 テストは `@ludiars/test-db` が渡す `test:...:` だけを
 *   受け付ける (Garnet の ACL はキーのパターンを持たないので、 ここで守る。 Excubitor の garnet-app)。
 * - 書くものは kvs-schema.ts の許可リストを通ったものだけ。 キーの書き込みは TTL が要り、 TTL を付けない書き込みの
 *   操作は口に無い。 hash の入れ替えと TTL、 数の加算と TTL は 1 つの MULTI で送る (TTL の無いキーが残る隙を作らない)。
 *   断るときは KvsSchemaError を投げ、 KVS には何も送らない。
 * - 生のコマンド (client) は外へ出さない。
 *
 * client は ioredis の形 (set / get / del / pexpire / hgetall / multi / publish) を持つもの。 テストでは偽の実装を渡す。
 * subscriber は購読専用の接続 (subscribe / on("message"))。
 *
 * SRP: 許可リストを通した KVS の操作だけ。 失敗を投げない包み (concordia-kvs.ts) と接続 (kvs-connection.ts) は別。
 */
import type { ConcordiaEvent } from "../events.js";
import { parseRelayedMessage, toRelayedMessage } from "./event-relay-inventory.js";
import {
  channelName,
  checkHashFields,
  checkStringValue,
  checkTtl,
  checkType,
  KvsSchemaError,
  keyName,
  readHashFields,
  type KvsKeyKind,
} from "./kvs-schema.js";

export const PRODUCTION_KEY_PREFIX = "concordia:";
/** `@ludiars/test-db` の `uniqueKeyPrefix` が作る形 (その道具の掃除が受け付ける形と同じ)。 */
const TEST_KEY_PREFIX = /^test:[a-z0-9_:-]+:$/;

type MultiResult = Array<[Error | null, unknown]> | null;

export interface KvsMulti {
  del(key: string): KvsMulti;
  hset(key: string, ...flat: string[]): KvsMulti;
  incr(key: string): KvsMulti;
  pexpire(key: string, ms: number): KvsMulti;
  exec(): Promise<MultiResult>;
}

/** コマンドを送る接続 (ioredis の形の一部)。 */
export interface KvsClient {
  set(key: string, value: string, ...options: Array<string | number>): Promise<string | null>;
  get(key: string): Promise<string | null>;
  del(...keys: string[]): Promise<number>;
  pexpire(key: string, ms: number): Promise<number>;
  hgetall(key: string): Promise<Record<string, string>>;
  publish(channel: string, message: string): Promise<number>;
  multi(): KvsMulti;
}

/** 購読の接続。 */
export interface KvsSubscriber {
  subscribe(...channels: string[]): Promise<unknown>;
  on(event: "message", listener: (channel: string, message: string) => void): unknown;
}

/** 接頭辞を確かめる。 本番の `concordia:` か、 テストの道具の `test:...:` だけ。 */
export function checkKeyPrefix(prefix: unknown): string {
  if (prefix === PRODUCTION_KEY_PREFIX || (typeof prefix === "string" && TEST_KEY_PREFIX.test(prefix))) return prefix as string;
  throw new KvsSchemaError("The KVS key prefix must be 'concordia:' or a test prefix 'test:...:'.");
}

export type RelayedEventListener = (event: ConcordiaEvent, origin: string) => void;

export interface KvsPort {
  readonly prefix: string;
  /** 文字列のキーを TTL 付きで書く。 `onlyIfAbsent` は NX。 書けたら true。 */
  setString(kind: KvsKeyKind, id: string | null, value: string, options: { ttlMs: number; onlyIfAbsent?: boolean }): Promise<boolean>;
  getString(kind: KvsKeyKind, id: string | null): Promise<string | null>;
  /** 値が `expected` のときだけ消す (自分の印だけを外す)。 消せたら true。 */
  removeIfValue(kind: KvsKeyKind, id: string | null, expected: string): Promise<boolean>;
  /** TTL を延ばす (キーが無ければ false)。 */
  extend(kind: KvsKeyKind, id: string | null, options: { ttlMs: number }): Promise<boolean>;
  remove(kind: KvsKeyKind, id: string | null): Promise<boolean>;
  /** hash を書き換え、 TTL を付け直す (1 つの MULTI)。 */
  writeHash(kind: KvsKeyKind, id: string | null, fields: Record<string, string | number>, options: { ttlMs: number }): Promise<true>;
  /** hash を読む。 許可した項目だけを返す。 無ければ null。 */
  readHash(kind: KvsKeyKind, id: string | null): Promise<Record<string, string | number> | null>;
  /** 数を 1 足して TTL を付け直す (INCR と PEXPIRE を 1 つの MULTI)。 足した後の数を返す。 */
  increment(kind: KvsKeyKind, id: string | null, options: { ttlMs: number }): Promise<number>;
  /** 数を読む。 無ければ 0。 */
  readCount(kind: KvsKeyKind, id: string | null): Promise<number>;
  /** イベントを中継する。 出さない種類なら送らずに false。 */
  publishEvent(event: ConcordiaEvent, origin: string): Promise<boolean>;
  /** 中継のイベントを受ける。 返す関数で外す。 SUBSCRIBE の完了は待たない。 */
  subscribeEvents(listener: RelayedEventListener): Promise<() => void>;
  /** 受け手の居る通り道を購読し直す (購読の接続がつながり直したとき)。 */
  resubscribe(): Promise<number>;
}

function checkMulti(results: MultiResult): Array<[Error | null, unknown]> {
  if (!results) throw new Error("KVS transaction was aborted");
  for (const [error] of results) if (error) throw error;
  return results;
}

/** 口を作る。 */
export function createKvsPort(options: { client: KvsClient; subscriber?: KvsSubscriber | null; prefix?: string }): KvsPort {
  const { client } = options;
  if (!client) throw new TypeError("A KVS port needs a client.");
  const subscriber = options.subscriber ?? null;
  const keyPrefix = checkKeyPrefix(options.prefix ?? PRODUCTION_KEY_PREFIX);
  const fullKey = (kind: KvsKeyKind, id: string | null): string => `${keyPrefix}${keyName(kind, id)}`;
  const eventsChannel = `${keyPrefix}${channelName("events")}`;
  const eventListeners = new Set<RelayedEventListener>();
  let subscribed = false;

  if (subscriber) {
    subscriber.on("message", (channel, raw) => {
      if (channel !== eventsChannel) return;
      // 許可リストに合わないメッセージは捨てる (別のものが同じ通り道に書いても受けない)。
      const message = parseRelayedMessage(raw);
      if (!message) return;
      for (const listener of eventListeners) {
        try {
          listener(message.event, message.origin);
        } catch {
          // 受け手の失敗で、 ほかの受け手と購読を止めない。
        }
      }
    });
  }

  return Object.freeze({
    prefix: keyPrefix,

    async setString(kind, id, value, { ttlMs, onlyIfAbsent = false }) {
      const key = fullKey(kind, id);
      checkStringValue(kind, value);
      const ttl = checkTtl(kind, ttlMs);
      const args: Array<string | number> = ["PX", ttl, ...(onlyIfAbsent ? ["NX"] : [])];
      return (await client.set(key, value, ...args)) === "OK";
    },

    async getString(kind, id) {
      checkType(kind, "string");
      const value = await client.get(fullKey(kind, id));
      if (value === null || value === undefined) return null;
      try {
        return checkStringValue(kind, value);
      } catch {
        return null;
      }
    },

    async removeIfValue(kind, id, expected) {
      checkStringValue(kind, expected);
      const key = fullKey(kind, id);
      // Lua を使わない (Garnet の ACL の権限に含めない)。 読んでから消すので、 間に別のプロセスが書き直した印を
      // 消すことがある。 消えるのは速さのための印だけ (正しさは DB) なので、 二重に走るだけで済む。
      if ((await client.get(key)) !== expected) return false;
      return (await client.del(key)) > 0;
    },

    async extend(kind, id, { ttlMs }) {
      const key = fullKey(kind, id);
      return (await client.pexpire(key, checkTtl(kind, ttlMs))) === 1;
    },

    async remove(kind, id) {
      return (await client.del(fullKey(kind, id))) > 0;
    },

    async writeHash(kind, id, fields, { ttlMs }) {
      const key = fullKey(kind, id);
      checkHashFields(kind, fields);
      const ttl = checkTtl(kind, ttlMs);
      const flat = Object.entries(fields).flatMap(([name, value]) => [name, String(value)]);
      checkMulti(await client.multi().del(key).hset(key, ...flat).pexpire(key, ttl).exec());
      return true;
    },

    async readHash(kind, id) {
      checkType(kind, "hash");
      const stored = await client.hgetall(fullKey(kind, id));
      if (!stored || Object.keys(stored).length === 0) return null;
      return readHashFields(kind, stored);
    },

    async increment(kind, id, { ttlMs }) {
      checkType(kind, "counter");
      const key = fullKey(kind, id);
      const ttl = checkTtl(kind, ttlMs);
      const results = checkMulti(await client.multi().incr(key).pexpire(key, ttl).exec());
      const value = Number(results[0]?.[1]);
      return Number.isSafeInteger(value) ? value : 0;
    },

    async readCount(kind, id) {
      checkType(kind, "counter");
      const raw = await client.get(fullKey(kind, id));
      if (raw === null || raw === undefined || !/^[0-9]{1,16}$/.test(raw)) return 0;
      return Number(raw);
    },

    async publishEvent(event, origin) {
      const message = toRelayedMessage(event, origin);
      if (!message) return false;
      await client.publish(eventsChannel, JSON.stringify(message));
      return true;
    },

    async subscribeEvents(listener) {
      if (!subscriber) throw new TypeError("This KVS port has no subscriber connection.");
      eventListeners.add(listener);
      if (!subscribed) {
        subscribed = true;
        Promise.resolve(subscriber.subscribe(eventsChannel)).catch(() => {
          // つながったときに resubscribe が送り直す。
        });
      }
      return () => { eventListeners.delete(listener); };
    },

    async resubscribe() {
      if (!subscriber || eventListeners.size === 0) return 0;
      await subscriber.subscribe(eventsChannel);
      return 1;
    },
  } satisfies KvsPort);
}
