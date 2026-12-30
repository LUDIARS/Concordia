import { delimiter, join } from "node:path";
import { describe, expect, it } from "vitest";
import { grokHeadlessArgs, grokHeadlessEnv, resolveGrokBinary } from "./command.js";
import { readGrokResult } from "./result.js";

describe("Grok CLI の起動の形", () => {
  const args = grokHeadlessArgs({ prompt: "指示\n--always-approve", model: "grok-4.7", home: "/home/grok" });
  const values = (flag: string) => args.flatMap((arg, i) => (i > 1 && arg === flag ? [args[i + 1]] : []));

  it("画面を開かない形 (-p、JSON の出力) で、指示は 1 つの引数のまま渡す", () => {
    expect(args.slice(0, 3)).toEqual(["-p", "指示\n--always-approve", "--verbatim"]);
    expect(values("--output-format")).toEqual(["json"]);
    expect(values("--model")).toEqual(["grok-4.7"]);
    expect(values("--cwd")).toEqual(["/home/grok"]);
  });

  it("何でも許す指定をせず、端末・ファイル・子エージェント・MCP の道具を渡さない", () => {
    const flags = args.slice(2);
    for (const flag of ["--always-approve", "--yolo", "--tools", "bypassPermissions"]) expect(flags).not.toContain(flag);
    expect(values("--permission-mode")).toEqual(["dontAsk"]);
    expect(flags).toContain("--no-subagents");
    expect(values("--disallowed-tools")[0]!.split(",")).toEqual(expect.arrayContaining(["run_terminal_cmd", "read_file", "search_replace", "write", "Agent"]));
    expect(values("--deny")).toEqual(["Bash", "Read", "Edit", "Write", "Grep", "MCPTool"]);
    expect(values("--allow")).toEqual(["WebSearch", "WebFetch"]);
  });

  it("env は必要な名前だけを渡す (API の鍵・Concordia の合言葉・フックの印は渡さない)", () => {
    expect(grokHeadlessEnv({
      Path: "p", USERPROFILE: "u", GROK_HOME: "g", XAI_API_KEY: "k", xai_api_key: "k", GROK_API_KEY: "k", CONCORDIA_HOOK: "1",
      CONCORDIA_TENDENTIA_TOKEN: "t", CONCORDIA_ADMIN_TOKEN: "a", LICTOR_SESSION: "s", ANTHROPIC_API_KEY: "k", NODE_OPTIONS: "x",
    })).toEqual({ Path: "p", USERPROFILE: "u", GROK_HOME: "g" });
  });

  it("CLI は既定の場所、PATH の順に探し、Windows では .exe だけを使う", () => {
    const env = { USERPROFILE: "/u", Path: ["/a", "/b"].join(delimiter) };
    const only = (...paths: string[]) => (path: string) => paths.includes(path);
    expect(resolveGrokBinary(env, only(join("/u", ".grok", "bin", "grok.exe"), join("/b", "grok.exe")), "win32")).toBe(join("/u", ".grok", "bin", "grok.exe"));
    expect(resolveGrokBinary(env, only(join("/b", "grok.exe")), "win32")).toBe(join("/b", "grok.exe"));
    expect(resolveGrokBinary(env, only(join("/a", "grok.cmd"), join("/a", "grok")), "win32")).toBeNull();
    expect(resolveGrokBinary({ ...env, GROK_HOME: "/g" }, only(join("/g", "bin", "grok")), "linux")).toBe(join("/g", "bin", "grok"));
  });
});

describe("Grok の返事の読み取り", () => {
  const reply = (text: unknown) => JSON.stringify({ text, stopReason: "end_turn" });

  it("返事の JSON を取り出す (囲みがあっても読む)", () => {
    for (const text of ['{"items": []}', '```json\n{"items": []}\n```', '\n```\n{"items": []}\n```\n']) {
      const result = readGrokResult(reply(text));
      expect(result.ok && JSON.parse(result.json)).toEqual({ items: [] });
    }
  });

  it("JSON のオブジェクト 1 つでなければ受け取らない", () => {
    expect(readGrokResult("")).toEqual({ ok: false, error: "grok_output_not_json" });
    expect(readGrokResult(JSON.stringify({ type: "error", message: "詳細" }))).toEqual({ ok: false, error: "grok_reported_error" });
    expect(readGrokResult(JSON.stringify({ stopReason: "x" }))).toEqual({ ok: false, error: "grok_output_without_text" });
    for (const text of ["調べました。", "[1]", "1", '調べました。\n{"items": []}']) {
      expect(readGrokResult(reply(text))).toEqual({ ok: false, error: "grok_answer_not_json" });
    }
  });
});
