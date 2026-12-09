import { describe, expect, it } from "vitest";
import { loadOrCreateKeyFile, type KeyFileSystem, type KeyProtector } from "./budget-key-file.js";
import {
  REQUESTER_KEY_INVALID_NOTICE,
  REQUESTER_KEY_MISSING_NOTICE,
  REQUESTER_KEY_UNREADABLE_NOTICE,
  resolveRequesterKeyring,
  resolveVendorUserIdKey,
  takeOrgBudgetKeyEnv,
} from "./org-budget-keys.js";
import { ORG_BUDGET_HMAC_KEYS_ENV } from "./requester-hmac.js";
import { ORG_BUDGET_VENDOR_ID_KEY_ENV, parseVendorUserIdKey, VendorUserIdKey } from "./vendor-user-id.js";

const FLIP: KeyProtector = {
  kind: "dpapi-current-user",
  protect: (plain) => Buffer.from(plain.map((b) => b ^ 0xff)),
  unprotect: (sealed) => Buffer.from(sealed.map((b) => b ^ 0xff)),
};

function memoryFs(): KeyFileSystem & { files: Map<string, string> } {
  const files = new Map<string, string>();
  return {
    files,
    exists: (path) => files.has(path),
    read: (path) => files.get(path)!,
    createExclusive: (path, text) => { if (files.has(path)) return false; files.set(path, text); return true; },
    restrictToCurrentUser: () => true,
  };
}

const KEY_FILE = "/data/org-budget-keys/requester-hmac.key";
const ENV_KEYS = `1:${Buffer.alloc(32, 1).toString("base64")}`;
const HMAC = "a".repeat(64);

describe("takeOrgBudgetKeyEnv", () => {
  it("2 つの鍵を env から取り出して消す", () => {
    const env: Record<string, string | undefined> = { [ORG_BUDGET_HMAC_KEYS_ENV]: ` ${ENV_KEYS} `, [ORG_BUDGET_VENDOR_ID_KEY_ENV]: "x", OTHER: "y" };
    expect(takeOrgBudgetKeyEnv(env)).toEqual({ requesterKeys: ENV_KEYS, vendorUserIdKey: "x" });
    expect(env).toEqual({ OTHER: "y" });
    expect(takeOrgBudgetKeyEnv({})).toEqual({ requesterKeys: null, vendorUserIdKey: null });
  });
});

describe("resolveRequesterKeyring (依頼者の HMAC の鍵)", () => {
  it("env に値があれば env が優先し、 鍵ファイルを作らない", () => {
    const fs = memoryFs();
    const resolved = resolveRequesterKeyring({ envRaw: ENV_KEYS, keyVersionsKnown: false, keyFile: KEY_FILE, protector: FLIP, fs });
    expect(resolved).toMatchObject({ source: "env", notice: null });
    expect(resolved.keyring?.versions()).toEqual([1]);
    expect(fs.files.size).toBe(0);
    expect(resolveRequesterKeyring({ envRaw: "1:short", keyVersionsKnown: true, keyFile: KEY_FILE, protector: FLIP, fs }))
      .toEqual({ keyring: null, source: "invalid", notice: REQUESTER_KEY_INVALID_NOTICE });
  });

  it("初めて (DB に鍵の版が無い) なら鍵ファイルを作り、 次は読む", () => {
    const fs = memoryFs();
    const created = resolveRequesterKeyring({ envRaw: null, keyVersionsKnown: false, keyFile: KEY_FILE, protector: FLIP, fs });
    expect(created).toMatchObject({ source: "created", notice: null });
    const loaded = resolveRequesterKeyring({ envRaw: null, keyVersionsKnown: true, keyFile: KEY_FILE, protector: FLIP, fs });
    expect(loaded.source).toBe("file");
    expect(loaded.keyring!.digest(1, "discord", "123456789012345678").hmac).toBe(created.keyring!.digest(1, "discord", "123456789012345678").hmac);
  });

  it("鍵を使ったことがあるのに鍵ファイルが消えていれば、 作り直さず鍵無し (fail-closed) で持ち主に知らせる", () => {
    const fs = memoryFs();
    resolveRequesterKeyring({ envRaw: null, keyVersionsKnown: false, keyFile: KEY_FILE, protector: FLIP, fs });
    fs.files.delete(KEY_FILE);
    const resolved = resolveRequesterKeyring({ envRaw: null, keyVersionsKnown: true, keyFile: KEY_FILE, protector: FLIP, fs });
    expect(resolved).toEqual({ keyring: null, source: "missing", notice: REQUESTER_KEY_MISSING_NOTICE });
    expect(fs.files.size).toBe(0);
    expect(resolved.notice).not.toMatch(/[A-Za-z0-9+/]{40,}/);
  });

  it("読めない鍵ファイルは上書きせず、 鍵無しで知らせる", () => {
    const fs = memoryFs();
    fs.files.set(KEY_FILE, "{}");
    expect(resolveRequesterKeyring({ envRaw: null, keyVersionsKnown: false, keyFile: KEY_FILE, protector: FLIP, fs }))
      .toEqual({ keyring: null, source: "unreadable", notice: REQUESTER_KEY_UNREADABLE_NOTICE });
    expect(fs.files.get(KEY_FILE)).toBe("{}");
  });
});

describe("仮名の ID の鍵 (事業者へ送る値)", () => {
  it("依頼者の HMAC から 16 進 64 文字の値を作る。 鍵が違えば値が変わり、 HMAC そのものではない", () => {
    const a = new VendorUserIdKey(Buffer.alloc(32, 1));
    const b = new VendorUserIdKey(Buffer.alloc(32, 2));
    expect(a.forRequester(HMAC)).toMatch(/^[0-9a-f]{64}$/);
    expect(a.forRequester(HMAC)).toBe(a.forRequester(HMAC));
    expect(a.forRequester(HMAC)).not.toBe(b.forRequester(HMAC));
    expect(a.forRequester(HMAC)).not.toBe(HMAC);
    expect(() => a.forRequester("123")).toThrow();
    expect(() => new VendorUserIdKey(Buffer.alloc(16))).toThrow();
    expect(JSON.stringify({ a })).not.toContain(Buffer.alloc(32, 1).toString("base64"));
    expect(String(a)).toBe("VendorUserIdKey");
  });

  it("env の base64 を読み、 壊れていれば鍵の値を出さずに断る", () => {
    expect(parseVendorUserIdKey(Buffer.alloc(32, 1).toString("base64")).forRequester(HMAC))
      .toBe(new VendorUserIdKey(Buffer.alloc(32, 1)).forRequester(HMAC));
    expect(() => parseVendorUserIdKey("not base64!")).toThrow(ORG_BUDGET_VENDOR_ID_KEY_ENV);
  });

  it("env が無ければ鍵ファイルを作って使う (照合に使わないので、 いつでも作ってよい)。 読めなければ送らない", () => {
    const fs = memoryFs();
    const file = "/data/org-budget-keys/vendor-user-id.key";
    const created = resolveVendorUserIdKey({ envRaw: null, keyFile: file, protector: FLIP, fs });
    expect(created.source).toBe("created");
    const loaded = resolveVendorUserIdKey({ envRaw: null, keyFile: file, protector: FLIP, fs });
    expect(loaded.source).toBe("file");
    expect(loaded.key!.forRequester(HMAC)).toBe(created.key!.forRequester(HMAC));
    fs.files.set(file, "broken");
    expect(resolveVendorUserIdKey({ envRaw: null, keyFile: file, protector: FLIP, fs })).toEqual({ key: null, source: "unreadable" });
    expect(resolveVendorUserIdKey({ envRaw: Buffer.alloc(32, 3).toString("base64"), keyFile: file, protector: FLIP, fs }).source).toBe("env");
  });

  it("依頼者の HMAC の鍵と仮名の ID の鍵は別のファイル", () => {
    const fs = memoryFs();
    resolveRequesterKeyring({ envRaw: null, keyVersionsKnown: false, keyFile: KEY_FILE, protector: FLIP, fs });
    resolveVendorUserIdKey({ envRaw: null, keyFile: "/data/org-budget-keys/vendor-user-id.key", protector: FLIP, fs });
    expect([...fs.files.keys()].sort()).toEqual(["/data/org-budget-keys/requester-hmac.key", "/data/org-budget-keys/vendor-user-id.key"]);
    expect(loadOrCreateKeyFile({ path: KEY_FILE, allowCreate: false, protector: FLIP, fs }).status).toBe("loaded");
  });
});
