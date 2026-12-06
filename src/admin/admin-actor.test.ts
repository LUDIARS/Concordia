import { describe, expect, it } from "vitest";

import { decideAdminActor } from "./admin-actor.js";
import { ADMIN_TOKEN_ENV, takeAdminTokenFromEnv } from "./admin-token-env.js";

describe("decideAdminActor", () => {
  it("トークンが設定されていなければ全て断る (fail-closed)", () => {
    expect(decideAdminActor("anything", null)).toEqual({ allowed: false, reason: "not_configured" });
    expect(decideAdminActor(null, null)).toEqual({ allowed: false, reason: "not_configured" });
    expect(decideAdminActor("", "")).toEqual({ allowed: false, reason: "not_configured" });
  });

  it("要求にトークンが無ければ missing", () => {
    expect(decideAdminActor(null, "secret")).toEqual({ allowed: false, reason: "missing" });
    expect(decideAdminActor("", "secret")).toEqual({ allowed: false, reason: "missing" });
  });

  it("一致したときだけ通す (長さが違っても例外にならない)", () => {
    expect(decideAdminActor("secret", "secret")).toEqual({ allowed: true });
    expect(decideAdminActor("secreT", "secret")).toEqual({ allowed: false, reason: "mismatch" });
    expect(decideAdminActor("s", "secret")).toEqual({ allowed: false, reason: "mismatch" });
  });
});

describe("takeAdminTokenFromEnv", () => {
  it("読んだトークンを env から消す (子プロセスへ受け継がせない)", () => {
    const env: NodeJS.ProcessEnv = { [ADMIN_TOKEN_ENV]: " secret ", OTHER: "x" };
    expect(takeAdminTokenFromEnv(env)).toBe("secret");
    expect(env).toEqual({ OTHER: "x" });
  });

  it("大文字小文字の違う写しも消す", () => {
    const env: NodeJS.ProcessEnv = { concordia_admin_token: "secret" };
    expect(takeAdminTokenFromEnv(env)).toBe("secret");
    expect(env).toEqual({});
  });

  it("空・空白だけは未設定", () => {
    const env: NodeJS.ProcessEnv = { [ADMIN_TOKEN_ENV]: "  " };
    expect(takeAdminTokenFromEnv(env)).toBeNull();
    expect(env).toEqual({});
    expect(takeAdminTokenFromEnv({})).toBeNull();
  });
});
