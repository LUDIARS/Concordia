import { describe, expect, it } from "vitest";
import { collectSecretEnvValues, redactPowerShellText } from "./output-redaction.js";

// 本物の形をした値はソースに置かず、実行時に組み立てる (流出検査に当たるため)。
const join = (...parts: string[]): string => parts.join("");

describe("PowerShell output redaction (CC-PSRUN-05)", () => {
  it.each([
    ["GitHub token", join("gh", "p_", "a1B2c3D4e5F6g7H8i9J0")],
    ["AWS key id", join("AK", "IA", "ABCDEFGHIJKLMNOP")],
    ["Google key", join("AI", "za", "SyA1234567890abcdefghijklmnopqrstu")],
    ["JWT", join("ey", "JhbGciOiJIUzI1NiJ9", ".", "eyJzdWIiOiIxMjM0NTYifQ", ".", "c2lnbmF0dXJlLXZhbHVl")],
    ["Discord token shape", join("M".repeat(24), ".", "Gabc12", ".", "x".repeat(30))],
  ])("masks a %s", (_label, secret) => {
    const out = redactPowerShellText(`value is ${secret} end`);
    expect(out).not.toContain(secret);
    expect(out).toContain("[REDACTED]");
  });

  it("masks private key blocks even when the end marker is cut off", () => {
    const begin = join("-----BEGIN ", "RSA PRIVATE", " KEY-----");
    const end = join("-----END ", "RSA PRIVATE", " KEY-----");
    expect(redactPowerShellText(`${begin}\nabc123\n${end}\nafter`)).toBe("[REDACTED]\nafter");
    expect(redactPowerShellText(`${begin}\nabc123`)).toBe("[REDACTED]");
  });

  it.each([
    ["password=hunter2hunter2", "hunter2"],
    ["DB_PASSWORD : s3cr3t-value", "s3cr3t-value"],
    ["API_KEY                        zzzz-1111-yyyy", "zzzz-1111"],
    ["Authorization: Bearer abcdefgh12345678", "abcdefgh12345678"],
    ["postgres://admin:p4ssw0rd@db.local/app", "p4ssw0rd"],
    ["ConnectionString=Server=x;Pwd=topsecret1", "topsecret1"],
  ])("masks %s", (line, secret) => {
    expect(redactPowerShellText(line)).not.toContain(secret);
  });

  it("masks values the Cc process itself holds, wherever they appear", () => {
    const value = join("known-", "value-", "0123456789");
    const known = collectSecretEnvValues({ DISCORD_TOKEN: value, PATH: "C:\\Windows", SHORT_TOKEN: "abc" });
    expect(known).toEqual([value]);
    expect(redactPowerShellText(`echo ${value}!`, known)).toBe("echo [REDACTED]!");
  });

  it("keeps ordinary output unchanged", () => {
    const text = "Name  Id\nnode  1234\ncommit 4537fd0aebdf1240e1ebd7bdb0bd02b1dd28a3f5\n日本語の出力";
    expect(redactPowerShellText(text)).toBe(text);
  });
});
