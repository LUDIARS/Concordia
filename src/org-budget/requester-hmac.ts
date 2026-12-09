/**
 * 依頼者の HMAC と鍵の版 (spec §10.2)。 予算の表には依頼者を、 管制ごとの鍵で作った HMAC だけで持つ (CC-OKB-INV-07)。
 *
 * - 形: HMAC-SHA-256 の 256 bit 全部 (16 進 64 文字)。 入力は `v1\n<platform>\n<ID>` に固定する。
 *   platform は `discord` / `slack`、 ID は受付が確かめたものを形で検証する。 形を変えるときは `v1` を上げる。
 * - 鍵: 管制ごとに別。 秘密の置き場から env `CONCORDIA_ORG_BUDGET_HMAC_KEYS` (`<版>:<base64>` をカンマ区切り) で渡し、
 *   起動時に取り出して env から消す (AI セッションへ env を引き継がせない)。 1 つの鍵は 32 バイト以上。
 *   鍵の値は DB・ログ・例外の文に出さない。 事業者へ送る仮名の ID の鍵 (§6.5)・本人のリンクの鍵 (§7.2) とは別。
 * - 照合は使える全部の版 (有効・廃止予定・漏えい) で行い、 書き込みは「有効」の最新の版で行う (漏えいの版では書かない)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §10.2
 */
import { createHmac } from "node:crypto";

export const REQUESTER_HMAC_FORMAT = "v1";
export const ORG_BUDGET_HMAC_KEYS_ENV = "CONCORDIA_ORG_BUDGET_HMAC_KEYS";
/** 鍵の最小の長さ (バイト)。 HMAC-SHA-256 のブロックの半分 = 出力と同じ 256 bit。 */
export const MIN_HMAC_KEY_BYTES = 32;

export type RequesterPlatform = "discord" | "slack";
export type HmacKeyState = "active" | "retiring" | "retired" | "leaked";

/** 照合に使える状態。 廃止した版は照合しない (ひも付けを失った人は新しい依頼者として数える)。 */
const MATCHABLE_STATES: ReadonlySet<HmacKeyState> = new Set(["active", "retiring", "leaked"]);

const ID_SHAPE: Record<RequesterPlatform, RegExp> = {
  discord: /^[0-9]{5,25}$/,
  slack: /^[A-Z0-9]{5,32}$/,
};

/** 受付が確かめた ID の形か。 */
export function isValidRequesterId(platform: RequesterPlatform, id: string): boolean {
  return ID_SHAPE[platform]?.test(id) ?? false;
}

export function requesterHmacInput(platform: RequesterPlatform, id: string): string {
  if (!isValidRequesterId(platform, id)) throw new Error(`invalid requester id for ${platform}`);
  return `${REQUESTER_HMAC_FORMAT}\n${platform}\n${id}`;
}

export interface RequesterDigest {
  version: number;
  hmac: string;
}

/** 管制の鍵の束。 鍵の値は外へ出さない (JSON・文字列にしても出ない)。 */
export class RequesterHmacKeyring {
  readonly #keys: ReadonlyMap<number, Buffer>;

  constructor(keys: ReadonlyArray<{ version: number; key: Buffer }>) {
    const map = new Map<number, Buffer>();
    for (const { version, key } of keys) {
      if (!Number.isInteger(version) || version <= 0) throw new Error(`invalid hmac key version: ${version}`);
      if (map.has(version)) throw new Error(`duplicate hmac key version: ${version}`);
      if (key.length < MIN_HMAC_KEY_BYTES) throw new Error(`hmac key v${version} is shorter than ${MIN_HMAC_KEY_BYTES} bytes`);
      map.set(version, Buffer.from(key));
    }
    this.#keys = map;
  }

  /** 持っている鍵の版 (小さい順)。 */
  versions(): number[] {
    return [...this.#keys.keys()].sort((a, b) => a - b);
  }

  has(version: number): boolean {
    return this.#keys.has(version);
  }

  digest(version: number, platform: RequesterPlatform, id: string): RequesterDigest {
    const key = this.#keys.get(version);
    if (!key) throw new Error(`hmac key v${version} is not loaded`);
    return { version, hmac: createHmac("sha256", key).update(requesterHmacInput(platform, id), "utf8").digest("hex") };
  }

  toJSON(): { versions: number[] } {
    return { versions: this.versions() };
  }

  toString(): string {
    return `RequesterHmacKeyring(v${this.versions().join(",v")})`;
  }
}

/** `<版>:<base64>` のカンマ区切りを読む。 壊れていれば例外 (文に鍵の値を出さない)。 */
export function parseHmacKeys(raw: string): Array<{ version: number; key: Buffer }> {
  const keys: Array<{ version: number; key: Buffer }> = [];
  for (const entry of raw.split(",").map((part) => part.trim()).filter(Boolean)) {
    const at = entry.indexOf(":");
    const version = Number(entry.slice(0, at));
    const encoded = entry.slice(at + 1);
    if (at <= 0 || !Number.isInteger(version) || version <= 0 || !/^[A-Za-z0-9+/_-]+={0,2}$/.test(encoded)) {
      throw new Error(`${ORG_BUDGET_HMAC_KEYS_ENV}: entry #${keys.length + 1} is malformed`);
    }
    keys.push({ version, key: Buffer.from(encoded.replace(/-/g, "+").replace(/_/g, "/"), "base64") });
  }
  return keys;
}

/**
 * env から鍵を取り出し、 env から消す (adapter の入口。 起動時に 1 回呼ぶ)。 無ければ null (組織キーの予算は使えない = 呼ばない)。
 */
export function takeRequesterHmacKeyringFromEnv(env: Record<string, string | undefined>): RequesterHmacKeyring | null {
  const raw = env[ORG_BUDGET_HMAC_KEYS_ENV];
  delete env[ORG_BUDGET_HMAC_KEYS_ENV];
  if (!raw?.trim()) return null;
  return new RequesterHmacKeyring(parseHmacKeys(raw));
}

export interface KeyVersionState {
  version: number;
  state: HmacKeyState;
}

export interface KeyPlan {
  /** 書き込みに使う版 (有効の最新で、 鍵がある)。 無ければ null。 */
  writeVersion: number | null;
  /** 照合に使う版 (鍵がある)。 */
  matchVersions: number[];
  /** 照合すべきなのに鍵が無い版。 1 つでもあれば、 その版の行を照合できない (fail-closed にする)。 */
  missingVersions: number[];
}

/** 版の状態 (DB) と持っている鍵から、 書き込みと照合に使う版を決める (純関数)。 */
export function planKeyVersions(states: readonly KeyVersionState[], loaded: readonly number[]): KeyPlan {
  const have = new Set(loaded);
  const matchable = states.filter((row) => MATCHABLE_STATES.has(row.state));
  const writable = states.filter((row) => row.state === "active" && have.has(row.version)).map((row) => row.version);
  return {
    writeVersion: writable.length > 0 ? Math.max(...writable) : null,
    matchVersions: matchable.filter((row) => have.has(row.version)).map((row) => row.version).sort((a, b) => a - b),
    missingVersions: matchable.filter((row) => !have.has(row.version)).map((row) => row.version).sort((a, b) => a - b),
  };
}

/**
 * 持っている全部の版で HMAC を作る (人ごとの削除・書き出しで、 どの版で書いた行も引けるようにする。 §10.2 の「照合は全部の版」)。
 * 受付の ID の形でなければ空 (その形の ID は HMAC の行を持ちえない)。
 */
export function requesterDigestsForAllVersions(keyring: RequesterHmacKeyring, platform: RequesterPlatform, id: string): RequesterDigest[] {
  if (!isValidRequesterId(platform, id)) return [];
  return keyring.versions().map((version) => keyring.digest(version, platform, id));
}
