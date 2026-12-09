/**
 * 組織キー予算の鍵ファイル (adapter)。 env に鍵が無いとき、 Cc のデータ用フォルダの中の鍵ファイルから鍵を読む。
 * 鍵ファイルも無く、 まだ一度も鍵を使っていなければ、 32 バイトの乱数の鍵を作って保存する (持ち主が手で鍵を作らなくてよい)。
 *
 * - 優先順: env (呼び出し側が先に取り出す) > 鍵ファイル > 初回だけ作る。
 * - 鍵ファイルは DB とは別のファイル (`<データ用フォルダ>/org-budget-keys/*.key`)。 DB を写しても鍵は付いてこない。
 * - 保存: Windows では DPAPI (CurrentUser) で暗号化し、 ACL を起動したユーザーだけに絞る (icacls)。
 *   DPAPI が使えなければ暗号化せずに ACL だけ絞る (警告を出す)。 Windows 以外は 0600 (フォルダは 0700)。
 * - 作るのは `allowCreate` のときだけ。 呼び出し側は「鍵をもう使ったことがある (DB に鍵の版がある)」なら作らせない。
 *   鍵ファイルを消したときに黙って別の鍵を作ると、 前の鍵の HMAC と照合できず同じ人が新しい依頼者として数えられるため。
 *   そのときは鍵が無いまま (fail-closed) にし、 呼び出し側が持ち主に知らせる。
 * - 壊れた・復号できない鍵ファイルは上書きしない (消えた鍵を作り直さないのと同じ理由)。
 * - 鍵の値はログ・例外の文に出さない。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §10.2
 */
import { spawnSync } from "node:child_process";
import { randomBytes } from "node:crypto";
import { chmodSync, closeSync, existsSync, mkdirSync, openSync, readFileSync, writeSync } from "node:fs";
import { userInfo } from "node:os";
import { dirname, join } from "node:path";

export const ORG_BUDGET_KEY_DIR = "org-budget-keys";
export const KEY_FILE_FORMAT = "concordia-org-budget-key/v1";
/** 作る鍵の長さ (バイト)。 */
export const GENERATED_KEY_BYTES = 32;

export type KeyProtection = "dpapi-current-user" | "none";

/** 鍵の中身を保存のときに包む口 (Windows は DPAPI)。 テストで差し替える。 */
export interface KeyProtector {
  readonly kind: KeyProtection;
  protect(plain: Buffer): Buffer;
  unprotect(sealed: Buffer): Buffer;
}

export interface StoredKey {
  version: number;
  key: Buffer;
}

interface KeyFileJson {
  format: string;
  protection: KeyProtection;
  /** 包んだ中身 (base64)。 中身は `{ keys: [{ version, key(base64) }] }` の JSON。 */
  payload: string;
}

export type KeyFileResult =
  | { status: "loaded"; keys: StoredKey[]; protection: KeyProtection }
  | { status: "created"; keys: StoredKey[]; protection: KeyProtection; aclRestricted: boolean }
  /** 鍵ファイルが無く、 作ってもいけない (もう鍵を使ったことがある)。 */
  | { status: "missing" }
  /** 鍵ファイルはあるが読めない (壊れている・別のユーザーの DPAPI など)。 上書きしない。 */
  | { status: "unreadable"; reason: string };

export function orgBudgetKeyFilePath(dataDir: string, name: string): string {
  return join(dataDir, ORG_BUDGET_KEY_DIR, `${name}.key`);
}

/** 何もしない口 (Windows 以外、 または DPAPI が使えないとき)。 */
export const PLAIN_PROTECTOR: KeyProtector = {
  kind: "none",
  protect: (plain) => Buffer.from(plain),
  unprotect: (sealed) => Buffer.from(sealed),
};

const DPAPI_SCRIPT = (op: "Protect" | "Unprotect") => [
  "$ErrorActionPreference='Stop'",
  "Add-Type -AssemblyName System.Security",
  "$in=[Console]::In.ReadToEnd().Trim()",
  `$out=[System.Security.Cryptography.ProtectedData]::${op}([Convert]::FromBase64String($in),$null,[System.Security.Cryptography.DataProtectionScope]::CurrentUser)`,
  "[Console]::Out.Write([Convert]::ToBase64String($out))",
].join(";");

function runDpapi(op: "Protect" | "Unprotect", data: Buffer): Buffer {
  // 値は標準入力で渡す (引数・env に載せない)。
  const result = spawnSync("powershell.exe", ["-NoProfile", "-NonInteractive", "-Command", DPAPI_SCRIPT(op)], {
    input: data.toString("base64"),
    encoding: "utf8",
    windowsHide: true,
    timeout: 30_000,
  });
  if (result.status !== 0 || typeof result.stdout !== "string" || !result.stdout.trim()) {
    throw new Error(`dpapi ${op.toLowerCase()} failed (exit=${String(result.status)})`);
  }
  return Buffer.from(result.stdout.trim(), "base64");
}

/** Windows の DPAPI (CurrentUser) の口。 */
export const DPAPI_PROTECTOR: KeyProtector = {
  kind: "dpapi-current-user",
  protect: (plain) => runDpapi("Protect", plain),
  unprotect: (sealed) => runDpapi("Unprotect", sealed),
};

/** この環境の既定の口。 */
export function defaultKeyProtector(platform: NodeJS.Platform = process.platform): KeyProtector {
  return platform === "win32" ? DPAPI_PROTECTOR : PLAIN_PROTECTOR;
}

/** 鍵ファイルの読み書きの口 (ACL を絞る処理を含む)。 テストで差し替える。 */
export interface KeyFileSystem {
  exists(path: string): boolean;
  read(path: string): string;
  /** 新しく作る (既にあれば false。 別のプロセスが先に作った)。 */
  createExclusive(path: string, text: string): boolean;
  /** 起動したユーザーだけが読み書きできるように絞る。 絞れなければ false。 */
  restrictToCurrentUser(path: string): boolean;
}

function restrictWindowsAcl(path: string): boolean {
  // `whoami` は `<ドメイン>\<ユーザー>` を返す。 読めなければユーザー名だけで渡す。
  const who = spawnSync("whoami", [], { windowsHide: true, encoding: "utf8", timeout: 30_000 });
  const account = who.status === 0 && typeof who.stdout === "string" && who.stdout.trim() ? who.stdout.trim() : userInfo().username;
  const result = spawnSync("icacls", [path, "/inheritance:r", "/grant:r", `${account}:F`], { windowsHide: true, encoding: "utf8", timeout: 30_000 });
  return result.status === 0;
}

export const NODE_KEY_FILE_SYSTEM: KeyFileSystem = {
  exists: (path) => existsSync(path),
  read: (path) => readFileSync(path, "utf8"),
  createExclusive: (path, text) => {
    mkdirSync(dirname(path), { recursive: true, mode: 0o700 });
    let fd: number;
    try {
      fd = openSync(path, "wx", 0o600);
    } catch (error) {
      if ((error as NodeJS.ErrnoException).code === "EEXIST") return false;
      throw error;
    }
    try {
      writeSync(fd, text);
    } finally {
      closeSync(fd);
    }
    return true;
  },
  restrictToCurrentUser: (path) => {
    if (process.platform === "win32") return restrictWindowsAcl(dirname(path)) && restrictWindowsAcl(path);
    try {
      chmodSync(dirname(path), 0o700);
      chmodSync(path, 0o600);
      return true;
    } catch {
      return false;
    }
  },
};

function encodeKeys(keys: readonly StoredKey[]): Buffer {
  return Buffer.from(JSON.stringify({ keys: keys.map((k) => ({ version: k.version, key: k.key.toString("base64") })) }), "utf8");
}

function decodeKeys(plain: Buffer): StoredKey[] {
  const parsed = JSON.parse(plain.toString("utf8")) as { keys?: unknown };
  if (!Array.isArray(parsed.keys) || parsed.keys.length === 0) throw new Error("no keys");
  return parsed.keys.map((entry: unknown) => {
    const e = entry as { version?: unknown; key?: unknown };
    if (!Number.isInteger(e.version) || (e.version as number) <= 0 || typeof e.key !== "string") throw new Error("malformed key entry");
    const key = Buffer.from(e.key, "base64");
    if (key.length < GENERATED_KEY_BYTES) throw new Error("key too short");
    return { version: e.version as number, key };
  });
}

function readKeyFile(fs: KeyFileSystem, path: string, protectors: readonly KeyProtector[]): KeyFileResult {
  let json: KeyFileJson;
  try {
    json = JSON.parse(fs.read(path)) as KeyFileJson;
  } catch {
    return { status: "unreadable", reason: "malformed" };
  }
  if (json.format !== KEY_FILE_FORMAT || typeof json.payload !== "string") return { status: "unreadable", reason: "unknown_format" };
  const protector = protectors.find((p) => p.kind === json.protection);
  if (!protector) return { status: "unreadable", reason: `protection_unavailable:${String(json.protection)}` };
  try {
    return { status: "loaded", keys: decodeKeys(protector.unprotect(Buffer.from(json.payload, "base64"))), protection: protector.kind };
  } catch {
    return { status: "unreadable", reason: "cannot_decrypt" };
  }
}

/**
 * 鍵ファイルを読む。 無ければ (allowCreate のときだけ) 作る。
 * 作るときは protector で包み、 包めなければ包まずに保存する (ACL は絞る)。
 */
export function loadOrCreateKeyFile(input: {
  path: string;
  allowCreate: boolean;
  /** 作るときの鍵の版。 */
  version?: number;
  protector?: KeyProtector;
  fs?: KeyFileSystem;
  random?: (bytes: number) => Buffer;
  log?: { warn(message: string): void };
}): KeyFileResult {
  const fs = input.fs ?? NODE_KEY_FILE_SYSTEM;
  const protector = input.protector ?? defaultKeyProtector();
  const readers = protector.kind === "none" ? [protector] : [protector, PLAIN_PROTECTOR];
  if (fs.exists(input.path)) return readKeyFile(fs, input.path, readers);
  if (!input.allowCreate) return { status: "missing" };

  const keys: StoredKey[] = [{ version: input.version ?? 1, key: (input.random ?? randomBytes)(GENERATED_KEY_BYTES) }];
  const plain = encodeKeys(keys);
  let used: KeyProtector = protector;
  let payload: Buffer;
  try {
    payload = protector.protect(plain);
  } catch (error) {
    input.log?.warn(`org-budget key file: ${(error as Error).message}; saving without encryption (ACL only)`);
    used = PLAIN_PROTECTOR;
    payload = plain;
  }
  const text = JSON.stringify({ format: KEY_FILE_FORMAT, protection: used.kind, payload: payload.toString("base64") } satisfies KeyFileJson);
  // 別のプロセスが同時に作ったら、 そちらの鍵を読む (2 つの鍵で書き合わない)。
  if (!fs.createExclusive(input.path, text)) return readKeyFile(fs, input.path, readers);
  const aclRestricted = fs.restrictToCurrentUser(input.path);
  if (!aclRestricted) input.log?.warn("org-budget key file: could not restrict the file to the current user");
  return { status: "created", keys, protection: used.kind, aclRestricted };
}
