import { describe, expect, it } from "vitest";
import { parseGen5ProjectsConfig } from "./project-config.js";

const ICE = {
  conflux_project: "ICE", praeforma_project: "01M4TQ22SZKTZ6M1NZ7W706PM1", ux_sources: ["Docs/Spec"],
  actio_assignee: null,
  replay: { command: "node", args: ["Tools/autoplay-run.mjs", "--json"], cwd: "D:/MELPOT/ICEUnityProjects" },
};

describe("parseGen5ProjectsConfig (CC-GEN5-DRIVE-01)", () => {
  it("未設定・空はどのプロジェクトも無効", () => {
    expect(parseGen5ProjectsConfig(undefined)).toEqual({});
    expect(parseGen5ProjectsConfig("  ")).toEqual({});
  });

  it("既定値を埋める (replay の時間切れ 120 分)", () => {
    const config = parseGen5ProjectsConfig(JSON.stringify({ ICE }));
    expect(config.ICE!.replay).toEqual({ ...ICE.replay, timeout_minutes: 120 });
    expect(parseGen5ProjectsConfig(JSON.stringify({ ICE: { conflux_project: "ICE", praeforma_project: "p" } })).ICE)
      .toEqual({ conflux_project: "ICE", praeforma_project: "p", ux_sources: [], actio_assignee: null, replay: null });
  });

  it("壊れた値は投げる (黙って無効にしない)", () => {
    expect(() => parseGen5ProjectsConfig("{")).toThrow(/CONCORDIA_GEN5_PROJECTS/);
    expect(() => parseGen5ProjectsConfig(JSON.stringify({ ICE: { conflux_project: "ICE" } }))).toThrow(/praeforma_project/);
    expect(() => parseGen5ProjectsConfig(JSON.stringify({ ICE: { ...ICE, replay: { ...ICE.replay, cwd: "relative" } } }))).toThrow();
    expect(() => parseGen5ProjectsConfig(JSON.stringify({ ICE: { ...ICE, unknown: 1 } }))).toThrow();
  });
});
