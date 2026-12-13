import { EventEmitter } from "node:events";
import { PassThrough } from "node:stream";
import { describe, expect, it } from "vitest";
import {
  GEN5_CALLIOPE_PERSONAL_ARGS, gen5CalliopeHome, gen5CalliopePersonalEnv, gen5PersonalOneShotWriter,
} from "./calliope-personal-one-shot.js";

function fakeChild(onStdin: (text: string, child: FakeChild) => void) {
  const child = new EventEmitter() as FakeChild;
  child.stdout = new PassThrough();
  child.stderr = new PassThrough();
  child.stdin = new PassThrough();
  child.kill = () => { child.emit("close", null); return true; };
  let input = "";
  child.stdin.on("data", (chunk) => { input += String(chunk); });
  child.stdin.on("finish", () => onStdin(input, child));
  return child;
}
type FakeChild = EventEmitter & { stdout: PassThrough; stderr: PassThrough; stdin: PassThrough; kill: () => boolean };

describe("gen5PersonalOneShotWriter (個人ログインの claude -p)", () => {
  it("ツール無しの引数で起動し、 プロンプトを stdin で渡して stdout を返す", async () => {
    const calls: Array<{ file: string; args: readonly string[]; cwd: string; env: NodeJS.ProcessEnv }> = [];
    const write = gen5PersonalOneShotWriter({
      home: process.cwd(),
      launch: async () => ({ file: "claude", prefixArgs: [] }),
      spawn: (file, args, options) => {
        calls.push({ file, args, cwd: options.cwd, env: options.env });
        return fakeChild((input, child) => {
          child.stdout.end(`echo:${input}`);
          setImmediate(() => child.emit("close", 0));
        }) as never;
      },
    });
    expect(await write("hello")).toEqual({ ok: true, text: "echo:hello" });
    expect(calls[0]!.args).toEqual(GEN5_CALLIOPE_PERSONAL_ARGS);
    expect(calls[0]!.cwd).toBe(process.cwd());
  });

  it("終了コードが 0 でなければ stderr を理由にして失敗", async () => {
    const write = gen5PersonalOneShotWriter({
      home: process.cwd(),
      launch: async () => ({ file: "claude", prefixArgs: [] }),
      spawn: () => fakeChild((_input, child) => {
        child.stderr.end("not logged in");
        setImmediate(() => child.emit("close", 1));
      }) as never,
    });
    expect(await write("x")).toEqual({ ok: false, error: "not logged in" });
  });

  it("時間切れなら止めて失敗にする", async () => {
    const write = gen5PersonalOneShotWriter({
      home: process.cwd(), timeoutMs: 20,
      launch: async () => ({ file: "claude", prefixArgs: [] }),
      spawn: () => fakeChild(() => { /* 応答しない */ }) as never,
    });
    expect(await write("x")).toEqual({ ok: false, error: "personal_one_shot_timeout" });
  });

  it("API キーと Cc のフックを子に渡さない (CLI のログインで動かす)", () => {
    const env = gen5CalliopePersonalEnv({ ANTHROPIC_API_KEY: "k", ANTHROPIC_AUTH_TOKEN: "t", CONCORDIA_HOOK: "1", PATH: "p" });
    expect(env).toEqual({ PATH: "p" });
  });

  it("作業フォルダはワークスペースの外 (LOCALAPPDATA 配下)", () => {
    expect(gen5CalliopeHome({ LOCALAPPDATA: "C:/L" }).replace(/\\/g, "/")).toBe("C:/L/Concordia/gen5-calliope-home");
  });
});
