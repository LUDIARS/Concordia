import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { describe, expect, it } from "vitest";
import { makeTestDir } from "../../tests/helpers/db.js";
import {
  KEY_FILE_FORMAT,
  loadOrCreateKeyFile,
  NODE_KEY_FILE_SYSTEM,
  orgBudgetKeyFilePath,
  PLAIN_PROTECTOR,
  type KeyFileSystem,
  type KeyProtector,
} from "./budget-key-file.js";

/** 中身を反転して包む口 (DPAPI の代わり)。 */
const FLIP: KeyProtector = {
  kind: "dpapi-current-user",
  protect: (plain) => Buffer.from(plain.map((b) => b ^ 0xff)),
  unprotect: (sealed) => Buffer.from(sealed.map((b) => b ^ 0xff)),
};
const BROKEN: KeyProtector = {
  kind: "dpapi-current-user",
  protect: () => { throw new Error("dpapi unavailable"); },
  unprotect: () => { throw new Error("dpapi unavailable"); },
};

function memoryFs(options: { restrict?: boolean; raceWinner?: string } = {}) {
  const files = new Map<string, string>();
  const restricted: string[] = [];
  const fs: KeyFileSystem = {
    exists: (path) => files.has(path),
    read: (path) => { const v = files.get(path); if (v === undefined) throw new Error("ENOENT"); return v; },
    createExclusive: (path, text) => {
      if (options.raceWinner !== undefined) { files.set(path, options.raceWinner); return false; }
      if (files.has(path)) return false;
      files.set(path, text);
      return true;
    },
    restrictToCurrentUser: (path) => { restricted.push(path); return options.restrict !== false; },
  };
  return { fs, files, restricted };
}

const PATH = "/data/org-budget-keys/requester-hmac.key";
const random = (bytes: number) => Buffer.alloc(bytes, 5);

describe("loadOrCreateKeyFile (組織キー予算の鍵ファイル)", () => {
  it("無ければ 32 バイトの乱数で作り、 包んで保存して ACL を絞る。 次の起動では同じ鍵を読む", () => {
    const { fs, files, restricted } = memoryFs();
    const created = loadOrCreateKeyFile({ path: PATH, allowCreate: true, protector: FLIP, fs, random });
    expect(created).toMatchObject({ status: "created", protection: "dpapi-current-user", aclRestricted: true });
    if (created.status !== "created") return;
    expect(created.keys).toEqual([{ version: 1, key: Buffer.alloc(32, 5) }]);
    expect(restricted).toEqual([PATH]);
    const stored = JSON.parse(files.get(PATH)!) as { format: string; protection: string; payload: string };
    expect(stored).toMatchObject({ format: KEY_FILE_FORMAT, protection: "dpapi-current-user" });
    // 保存した中身に鍵の値 (base64) がそのまま出ない。
    expect(files.get(PATH)).not.toContain(Buffer.alloc(32, 5).toString("base64"));
    const loaded = loadOrCreateKeyFile({ path: PATH, allowCreate: false, protector: FLIP, fs });
    expect(loaded).toEqual({ status: "loaded", keys: created.keys, protection: "dpapi-current-user" });
  });

  it("作ってはいけないとき (もう鍵を使った) に無ければ missing。 作らない", () => {
    const { fs, files } = memoryFs();
    expect(loadOrCreateKeyFile({ path: PATH, allowCreate: false, protector: FLIP, fs })).toEqual({ status: "missing" });
    expect(files.size).toBe(0);
  });

  it("読めない鍵ファイル (壊れている・別のユーザーの DPAPI) は unreadable で、 上書きしない", () => {
    const { fs, files } = memoryFs();
    files.set(PATH, "not json");
    expect(loadOrCreateKeyFile({ path: PATH, allowCreate: true, protector: FLIP, fs })).toEqual({ status: "unreadable", reason: "malformed" });
    expect(files.get(PATH)).toBe("not json");
    loadOrCreateKeyFile({ path: "/other.key", allowCreate: true, protector: FLIP, fs, random });
    files.set(PATH, files.get("/other.key")!);
    expect(loadOrCreateKeyFile({ path: PATH, allowCreate: true, protector: BROKEN, fs })).toEqual({ status: "unreadable", reason: "cannot_decrypt" });
    expect(loadOrCreateKeyFile({ path: PATH, allowCreate: true, protector: PLAIN_PROTECTOR, fs }))
      .toEqual({ status: "unreadable", reason: "protection_unavailable:dpapi-current-user" });
  });

  it("包めなければ包まずに保存し (ACL だけ)、 警告を出す。 ACL を絞れなければそれも知らせる", () => {
    const { fs } = memoryFs({ restrict: false });
    const warnings: string[] = [];
    const created = loadOrCreateKeyFile({ path: PATH, allowCreate: true, protector: BROKEN, fs, random, log: { warn: (m) => warnings.push(m) } });
    expect(created).toMatchObject({ status: "created", protection: "none", aclRestricted: false });
    expect(warnings.join("\n")).toContain("saving without encryption");
    expect(warnings.join("\n")).toContain("could not restrict");
    // 包まずに保存した鍵は、 DPAPI の口でも読める。
    expect(loadOrCreateKeyFile({ path: PATH, allowCreate: false, protector: BROKEN, fs })).toMatchObject({ status: "loaded", protection: "none" });
  });

  it("別のプロセスが先に作ったら、 そちらの鍵を読む", () => {
    const first = memoryFs();
    loadOrCreateKeyFile({ path: PATH, allowCreate: true, protector: FLIP, fs: first.fs, random: (n) => Buffer.alloc(n, 9) });
    const { fs } = memoryFs({ raceWinner: first.files.get(PATH)! });
    const result = loadOrCreateKeyFile({ path: PATH, allowCreate: true, protector: FLIP, fs, random });
    expect(result).toMatchObject({ status: "loaded", keys: [{ version: 1, key: Buffer.alloc(32, 9) }] });
  });

  it("実際のファイルでは DB と別のフォルダ (org-budget-keys) に作る", () => {
    const dir = makeTestDir("concordia-okb-key-");
    const path = orgBudgetKeyFilePath(dir, "requester-hmac");
    expect(path).toBe(join(dir, "org-budget-keys", "requester-hmac.key"));
    const created = loadOrCreateKeyFile({ path, allowCreate: true, protector: PLAIN_PROTECTOR, fs: NODE_KEY_FILE_SYSTEM, random });
    expect(created.status).toBe("created");
    expect(existsSync(path)).toBe(true);
    expect(JSON.parse(readFileSync(path, "utf8"))).toMatchObject({ format: KEY_FILE_FORMAT, protection: "none" });
    expect(loadOrCreateKeyFile({ path, allowCreate: false, protector: PLAIN_PROTECTOR })).toMatchObject({ status: "loaded" });
  });
});
