/**
 * KVS に置いてよいものの許可リスト (spec/feature/kvs-signals.md の SPEC-CC-KVS-SCHEMA)。
 *
 * 決まり (移行の設計 §2.1 の 3・4、 §4.2):
 * - 置くのは内部の ID・件数・状態・時刻だけ。 人の発言・プロンプト・transcript・本文・パス・人の platform ID は置かない。
 *   人ごとのキーは、 管制ごとの鍵で作った HMAC (16 進 64 文字) にする (kvs-requester-key.ts)。 pub/sub の中身も同じ。
 * - キーにはすべて TTL を付ける。 種類ごとに TTL の下限と上限を決め、 外れる書き込みは断る。
 * - 種類に無い項目・形の合わない値・種類に無い操作は断る。
 *
 * ここに無い種類は口 (kvs-port.ts) を通らない。 種類を足すときは、 この表と spec の棚卸しの表を一緒に直す。
 * イベントバスの中継の中身は、 種類ごとの許可リスト (event-relay-inventory.ts) が決める。
 *
 * SRP: 許可リストと、 それに照らす純粋な検査だけ。
 */

/** 許可リストに合わない書き込み・読み取り。 口はこれを投げ、 KVS には何も送らない。 */
export class KvsSchemaError extends Error {
  constructor(message: string) {
    super(message);
    this.name = "KvsSchemaError";
  }
}

export type FieldCheck = (value: unknown) => boolean;

const HEX_TOKEN = /^[0-9a-f]{16,64}$/;
const HMAC_HEX = /^[0-9a-f]{64}$/;
/** Discord の ID の形 (5 桁以上の数字だけ)。 内部 ID がこの形なら人の ID と見分けられないので断る。 */
const PLATFORM_ID_LIKE = /^[0-9]{5,}$/;
/** Slack の ID の形 (U・W・B・T で始まる大文字と数字)。 */
const SLACK_ID_LIKE = /^[UWBT][A-Z0-9]{7,}$/;
const INTERNAL_ID = /^[A-Za-z0-9][A-Za-z0-9_.:-]{0,127}$/;
const WORD = /^[a-z0-9][a-z0-9_.:-]{0,63}$/;
const COUNT_MAX = 1_000_000_000;

export const hexToken: FieldCheck = (value) => typeof value === "string" && HEX_TOKEN.test(value);
export const hmacHex: FieldCheck = (value) => typeof value === "string" && HMAC_HEX.test(value);
export const count: FieldCheck = (value) => Number.isSafeInteger(value) && (value as number) >= 0 && (value as number) <= COUNT_MAX;
/** 秒か ms の時刻 (正の整数)。 */
export const epoch: FieldCheck = (value) => Number.isSafeInteger(value) && (value as number) > 0;
export const percent: FieldCheck = (value) => typeof value === "number" && Number.isFinite(value) && value >= 0 && value <= 1000;
/** 決まった語 (小文字・数字・`_.:-`)。 本文を通さないため長さも絞る。 */
export const word: FieldCheck = (value) => typeof value === "string" && WORD.test(value);
export const oneOf = (values: readonly string[]): FieldCheck => (value) => typeof value === "string" && values.includes(value);
export const orNull = (check: FieldCheck): FieldCheck => (value) => value === null || check(value);
export const listOf = (check: FieldCheck, max = 32): FieldCheck =>
  (value) => Array.isArray(value) && value.length <= max && value.every(check);
export const bool: FieldCheck = (value) => typeof value === "boolean";

/**
 * 内部の ID (セッション・run・行の id・UUID など)。 人の platform ID の形のものは通さない
 * (数字だけの長い ID と Slack の利用者の ID の形)。
 */
export const internalId: FieldCheck = (value) =>
  typeof value === "string" && INTERNAL_ID.test(value) && !PLATFORM_ID_LIKE.test(value) && !SLACK_ID_LIKE.test(value);
/** 行の数の id。 */
export const rowId: FieldCheck = (value) => Number.isSafeInteger(value) && (value as number) >= 0;

export type KeyType = "string" | "hash" | "counter";

export interface KeySpec {
  readonly type: KeyType;
  /** 接頭辞の後ろに付く名前。 */
  readonly key: (id?: string) => string;
  /** id の検査。 無い種類は id を取らない。 */
  readonly id?: FieldCheck;
  /** string の値の検査。 */
  readonly value?: FieldCheck;
  /** hash の項目。 */
  readonly fields?: Readonly<Record<string, FieldCheck>>;
  /** [下限, 上限] (ms)。 */
  readonly ttlMs: readonly [number, number];
}

/** 速さのための排他の名前 (正しさは DB が持つ。 KVS が消えても二重に走るだけ)。 */
export const SPEED_LOCK_NAMES = Object.freeze(["codex-rate-limits"] as const);
export type SpeedLockName = (typeof SPEED_LOCK_NAMES)[number];

/** 相談の上限に達した印の理由 (org-budget の断る理由のうち、 その日のうちは変わらないもの)。 */
export const CONSULT_LIMIT_MARK_REASONS = Object.freeze(["person_day", "person_month"] as const);
export type ConsultLimitMarkReason = (typeof CONSULT_LIMIT_MARK_REASONS)[number];

const CONSULT_LIMIT_MARK_ID = /^(?:0|[1-9][0-9]{0,15}):(person_day|person_month):[0-9a-f]{64}$/;

/** Codex の枠の写し (cost-rate.ts の CostRate の数と語だけ)。 */
export const CODEX_RATE_FIELDS = Object.freeze({
  used5h: percent,
  usedWeekly: percent,
  reset5hAt: epoch,
  resetWeeklyAt: epoch,
  plan: word,
  absentWindows: oneOf(["fiveHour", "weekly", "fiveHour,weekly"]),
  /** 取得した時刻 (ms)。 */
  observedAt: epoch,
  /** 値が取れなかった (null) ことの印。 */
  empty: oneOf(["1"]),
});

const SECOND = 1_000;
const MINUTE = 60 * SECOND;
const HOUR = 60 * MINUTE;

export const KVS_KEYS = Object.freeze({
  /** セッションの presence。 値は最後に見た時刻 (秒)。 */
  sessionPresence: Object.freeze({
    type: "string",
    key: (id?: string) => `presence:session:${id}`,
    id: internalId,
    value: (value: unknown) => typeof value === "string" && /^[1-9][0-9]{0,15}$/.test(value),
    ttlMs: Object.freeze([30 * SECOND, 60 * SECOND] as const),
  }),
  /** セッションの last_seen_at を DB へ書いた印 (DB への書き込みを間引く)。 */
  sessionPresenceDbMark: Object.freeze({
    type: "string",
    key: (id?: string) => `presence:db:${id}`,
    id: internalId,
    value: oneOf(["1"]),
    ttlMs: Object.freeze([10 * SECOND, 120 * SECOND] as const),
  }),
  /** 速さのための排他。 値は取ったプロセスの印。 */
  speedLock: Object.freeze({
    type: "string",
    key: (id?: string) => `lock:${id}`,
    id: oneOf(SPEED_LOCK_NAMES),
    value: hexToken,
    ttlMs: Object.freeze([1 * SECOND, 120 * SECOND] as const),
  }),
  /** Codex の枠の写し (プロセスの間で使い回すキャッシュ)。 */
  codexRateCache: Object.freeze({
    type: "hash",
    key: () => "cache:codex-rate",
    fields: CODEX_RATE_FIELDS,
    ttlMs: Object.freeze([1 * MINUTE, 1 * HOUR] as const),
  }),
  /** 相談の上限に達した依頼者の印 (`<世代>:<理由>:<依頼者の HMAC>`)。 早く断るのにだけ使う。 */
  consultLimitMark: Object.freeze({
    type: "counter",
    key: (id?: string) => `consult:limit:${id}`,
    id: (value: unknown) => typeof value === "string" && CONSULT_LIMIT_MARK_ID.test(value),
    ttlMs: Object.freeze([1 * MINUTE, 25 * HOUR] as const),
  }),
  /** 相談の上限の印の世代 (管理の画面で上限を変えたら上げる。 古い世代の印は読まれなくなる)。 */
  consultLimitEpoch: Object.freeze({
    type: "counter",
    key: () => "consult:limit:epoch",
    ttlMs: Object.freeze([1 * HOUR, 26 * HOUR] as const),
  }),
} satisfies Record<string, KeySpec>);

export type KvsKeyKind = keyof typeof KVS_KEYS;

/** pub/sub の通り道。 中身の検査は通り道ごとの関数が持つ (イベントは event-relay-inventory.ts)。 */
export const KVS_CHANNELS = Object.freeze({
  /** イベントバスの中継。 */
  events: Object.freeze({ channel: "events" }),
});

export type KvsChannelKind = keyof typeof KVS_CHANNELS;

function describe(kind: string): string {
  return `KVS entry '${kind}'`;
}

export function keySpec(kind: string): KeySpec {
  const spec = Object.hasOwn(KVS_KEYS, kind) ? (KVS_KEYS as Record<string, KeySpec>)[kind] : undefined;
  if (!spec) throw new KvsSchemaError(`Unknown KVS key kind '${kind}'.`);
  return spec;
}

export function channelName(kind: string): string {
  const spec = Object.hasOwn(KVS_CHANNELS, kind) ? (KVS_CHANNELS as Record<string, { channel: string }>)[kind] : undefined;
  if (!spec) throw new KvsSchemaError(`Unknown KVS channel kind '${kind}'.`);
  return spec.channel;
}

/** 種類の名前 (接頭辞の後ろ)。 id の要る種類は id を確かめる。 */
export function keyName(kind: string, id?: string | null): string {
  const spec = keySpec(kind);
  if (spec.id) {
    if (!spec.id(id)) throw new KvsSchemaError(`${describe(kind)} needs an id of the allowed shape.`);
    return spec.key(id as string);
  }
  if (id !== undefined && id !== null) throw new KvsSchemaError(`${describe(kind)} takes no id.`);
  return spec.key();
}

/** 種類の型が合うか。 */
export function checkType(kind: string, type: KeyType): KeySpec {
  const spec = keySpec(kind);
  if (spec.type !== type) throw new KvsSchemaError(`${describe(kind)} is not a ${type} key.`);
  return spec;
}

/** TTL が種類の範囲にあるか。 無い・範囲の外は断る。 */
export function checkTtl(kind: string, ttlMs: unknown): number {
  const [minimum, maximum] = keySpec(kind).ttlMs;
  if (!Number.isSafeInteger(ttlMs)) throw new KvsSchemaError(`${describe(kind)} must be written with a TTL (ms).`);
  if ((ttlMs as number) < minimum || (ttlMs as number) > maximum) {
    throw new KvsSchemaError(`${describe(kind)} TTL must be ${minimum}-${maximum} ms.`);
  }
  return ttlMs as number;
}

export function checkStringValue(kind: string, value: unknown): string {
  const spec = checkType(kind, "string");
  if (!spec.value?.(value)) throw new KvsSchemaError(`${describe(kind)} has a value of the wrong shape.`);
  return value as string;
}

/** 許可した項目だけの object か (`required` は必ず要る)。 */
export function checkFields(
  label: string,
  allowed: Readonly<Record<string, FieldCheck>>,
  fields: unknown,
  required: readonly string[] = [],
): Record<string, unknown> {
  if (!fields || typeof fields !== "object" || Array.isArray(fields)) throw new KvsSchemaError(`${label} needs an object of fields.`);
  const entries = Object.entries(fields);
  for (const [name, value] of entries) {
    if (!Object.hasOwn(allowed, name)) throw new KvsSchemaError(`${label} does not allow the field '${name}'.`);
    if (!allowed[name]!(value)) throw new KvsSchemaError(`${label} field '${name}' has a value of the wrong shape.`);
  }
  for (const name of required) {
    if (!Object.hasOwn(fields, name)) throw new KvsSchemaError(`${label} needs the field '${name}'.`);
  }
  return fields as Record<string, unknown>;
}

export function checkHashFields(kind: string, fields: unknown): Record<string, unknown> {
  const spec = checkType(kind, "hash");
  const checked = checkFields(describe(kind), spec.fields ?? {}, fields);
  if (Object.keys(checked).length === 0) throw new KvsSchemaError(`${describe(kind)} needs at least one field.`);
  return checked;
}

/** 読んだ hash を、 許可した項目と形のものだけにする (数の項目は数に戻す)。 */
export function readHashFields(kind: string, stored: Record<string, string>): Record<string, string | number> {
  const spec = checkType(kind, "hash");
  const allowed = spec.fields ?? {};
  const out: Record<string, string | number> = {};
  for (const [name, raw] of Object.entries(stored)) {
    if (!Object.hasOwn(allowed, name)) continue;
    const asNumber = /^-?[0-9]+(?:\.[0-9]+)?$/.test(raw) ? Number(raw) : null;
    if (asNumber !== null && allowed[name]!(asNumber)) out[name] = asNumber;
    else if (allowed[name]!(raw)) out[name] = raw;
  }
  return out;
}

/** 相談の上限の印の id。 */
export function consultLimitMarkId(epochValue: number, reason: ConsultLimitMarkReason, requesterHash: string): string {
  return `${epochValue}:${reason}:${requesterHash}`;
}
