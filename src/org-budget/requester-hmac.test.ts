import { createHmac } from "node:crypto";
import { describe, expect, it } from "vitest";
import {
  isValidRequesterId, MIN_HMAC_KEY_BYTES, ORG_BUDGET_HMAC_KEYS_ENV, parseHmacKeys, planKeyVersions, requesterHmacInput, RequesterHmacKeyring,
  takeRequesterHmacKeyringFromEnv,
} from "./requester-hmac.js";

const key1 = Buffer.alloc(32, 1);
const key2 = Buffer.alloc(48, 2);

describe("HMAC の入力の形 (v1)", () => {
  it("`v1\\n<platform>\\n<ID>` に固定する", () => {
    expect(requesterHmacInput("discord", "123456789012345678")).toBe("v1\ndiscord\n123456789012345678");
    expect(requesterHmacInput("slack", "U0123ABCD")).toBe("v1\nslack\nU0123ABCD");
  });

  it("確かめた形の ID だけを受ける (改行・区切りを混ぜさせない)", () => {
    expect(isValidRequesterId("discord", "123456789012345678")).toBe(true);
    expect(isValidRequesterId("discord", "12a")).toBe(false);
    expect(isValidRequesterId("slack", "U0123ABCD")).toBe(true);
    expect(isValidRequesterId("slack", "u0123abcd")).toBe(false);
    expect(() => requesterHmacInput("discord", "1\nslack\n2")).toThrow();
    expect(() => requesterHmacInput("line" as never, "12345")).toThrow();
  });
});

describe("RequesterHmacKeyring", () => {
  const ring = new RequesterHmacKeyring([{ version: 1, key: key1 }, { version: 2, key: key2 }]);

  it("HMAC-SHA-256 の 256 bit 全部 (16 進 64 文字)", () => {
    const digest = ring.digest(1, "discord", "123456789012345678");
    expect(digest.version).toBe(1);
    expect(digest.hmac).toMatch(/^[0-9a-f]{64}$/);
    expect(digest.hmac).toBe(createHmac("sha256", key1).update("v1\ndiscord\n123456789012345678").digest("hex"));
  });

  it("版・platform で値が変わり、 同じ入力なら同じ値", () => {
    const a = ring.digest(1, "discord", "123456789012345678").hmac;
    expect(ring.digest(1, "discord", "123456789012345678").hmac).toBe(a);
    expect(ring.digest(2, "discord", "123456789012345678").hmac).not.toBe(a);
    expect(ring.digest(1, "slack", "U0123456789").hmac).not.toBe(ring.digest(1, "slack", "U0123456780").hmac);
  });

  it("鍵の値を文字列・JSON に出さない", () => {
    expect(JSON.stringify(ring)).toBe('{"versions":[1,2]}');
    expect(String(ring)).toBe("RequesterHmacKeyring(v1,v2)");
    expect(String(ring)).not.toContain(key1.toString("base64"));
  });

  it("短い鍵・重なる版・読んでいない版を受けない", () => {
    expect(() => new RequesterHmacKeyring([{ version: 1, key: Buffer.alloc(MIN_HMAC_KEY_BYTES - 1) }])).toThrow(/shorter/);
    expect(() => new RequesterHmacKeyring([{ version: 1, key: key1 }, { version: 1, key: key2 }])).toThrow(/duplicate/);
    expect(() => new RequesterHmacKeyring([{ version: 0, key: key1 }])).toThrow(/version/);
    expect(() => ring.digest(3, "discord", "123456789012345678")).toThrow(/not loaded/);
  });
});

describe("鍵を env から取り出す", () => {
  it("`<版>:<base64>` のカンマ区切りを読み、 env から消す", () => {
    const env: Record<string, string | undefined> = { [ORG_BUDGET_HMAC_KEYS_ENV]: ` 1:${key1.toString("base64")} , 2:${key2.toString("base64url")}`, OTHER: "x" };
    const ring = takeRequesterHmacKeyringFromEnv(env);
    expect(ring?.versions()).toEqual([1, 2]);
    expect(env).toEqual({ OTHER: "x" });
    expect(ring!.digest(2, "discord", "12345").hmac).toBe(createHmac("sha256", key2).update("v1\ndiscord\n12345").digest("hex"));
  });

  it("無ければ null", () => {
    expect(takeRequesterHmacKeyringFromEnv({})).toBeNull();
    expect(takeRequesterHmacKeyringFromEnv({ [ORG_BUDGET_HMAC_KEYS_ENV]: " " })).toBeNull();
  });

  it("壊れた値は例外にし、 文に鍵の値を出さない", () => {
    const secret = key1.toString("base64");
    for (const raw of [`x:${secret}`, secret, `1:${secret}!`, `-1:${secret}`]) {
      let message = "";
      try { parseHmacKeys(raw); } catch (error) { message = (error as Error).message; }
      expect(message).toMatch(/malformed/);
      expect(message).not.toContain(secret);
    }
  });
});

describe("planKeyVersions", () => {
  it("書き込みは「有効」の最新で鍵があるもの。 照合は有効・廃止予定・漏えい", () => {
    const plan = planKeyVersions([
      { version: 1, state: "retired" }, { version: 2, state: "retiring" }, { version: 3, state: "leaked" }, { version: 4, state: "active" },
    ], [1, 2, 3, 4]);
    expect(plan).toEqual({ writeVersion: 4, matchVersions: [2, 3, 4], missingVersions: [] });
  });

  it("漏えいの版では書かない", () => {
    expect(planKeyVersions([{ version: 1, state: "active" }, { version: 2, state: "leaked" }], [1, 2]).writeVersion).toBe(1);
    expect(planKeyVersions([{ version: 1, state: "leaked" }], [1]).writeVersion).toBeNull();
  });

  it("照合すべき版の鍵が無ければ missing に出す", () => {
    expect(planKeyVersions([{ version: 1, state: "retiring" }, { version: 2, state: "active" }], [2]))
      .toEqual({ writeVersion: 2, matchVersions: [2], missingVersions: [1] });
    expect(planKeyVersions([{ version: 1, state: "active" }], []).writeVersion).toBeNull();
  });
});
