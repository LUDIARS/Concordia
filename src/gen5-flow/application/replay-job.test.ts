import { describe, expect, it } from "vitest";
import { ProcessGen5ReplayLauncher } from "../adapters/replay-launcher.js";
import type { Gen5EnabledProject, Gen5EventInput } from "./driver-ports.js";
import { Gen5ReplayJob } from "./replay-job.js";

const replay = { command: process.execPath, args: ["-e", "process.exit(0)"], cwd: process.cwd(), timeout_minutes: 1 };
const PROJECT: Gen5EnabledProject = {
  code: "ICE", name: "ICE", repoPath: null,
  config: { conflux_project: "ICE", praeforma_project: "p", ux_sources: [], actio_assignee: null, replay },
};

describe("Gen5ReplayJob (CC-GEN5-DRIVE-07)", () => {
  it("argv をシェル無しで起動し、 起動 (cc:gen5-replay-started) と終わり方を積む", async () => {
    const records: Gen5EventInput[] = [];
    const job = new Gen5ReplayJob({ writer: { record: async (input) => { records.push(input); return true; } }, launcher: new ProcessGen5ReplayLauncher() });
    const outcome = await job.run({
      key: "replay:x", kind: "replay", project_code: "ICE", origin_key: "ICE:sha", state: "running", attempts: 0, next_attempt_at: 0,
      payload: JSON.stringify({ merge_commit_sha: "a".repeat(40), branch: "mtdev" }), last_error: null,
    }, PROJECT, new AbortController().signal);
    expect(outcome).toEqual({ kind: "done" });
    expect(records.map((r) => r.kind)).toEqual(["gen5-replay-started", "gen5-replay-finished"]);
    expect(records[1]!.summary).toContain("exit 0");
  });

  it("0 以外の終わり方・起動できないものは失敗として積む (シェルの解釈はしない)", async () => {
    const launcher = new ProcessGen5ReplayLauncher();
    expect(await launcher.run({ ...replay, args: ["-e", "process.exit(3)"] }, new AbortController().signal))
      .toEqual({ exitCode: 3, timedOut: false, error: null });
    expect(await launcher.run({ ...replay, command: "no-such-command-gen5 && echo x" }, new AbortController().signal))
      .toMatchObject({ exitCode: null, error: "ENOENT" });
  });

  it("停止すると子を止める", async () => {
    const controller = new AbortController();
    const running = new ProcessGen5ReplayLauncher().run({ ...replay, args: ["-e", "setTimeout(() => {}, 60000)"] }, controller.signal);
    setTimeout(() => controller.abort(), 200);
    const outcome = await running;
    expect(outcome.exitCode === 0).toBe(false);
  });
});
