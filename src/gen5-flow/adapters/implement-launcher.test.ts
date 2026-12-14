import { describe, expect, it, vi } from "vitest";
import { PERSONAL_CONTRACT_REFUSED } from "../../personal-contract/launch-origin.js";
import type { Gen5EnabledProject } from "../application/driver-ports.js";
import { SessionGen5ImplementLauncher } from "./implement-launcher.js";

const PROJECT: Gen5EnabledProject = {
  code: "ICE", name: "ICE", repoPath: "D:/MELPOT/ICEUnityProjects",
  config: { conflux_project: "ICE", praeforma_project: "p", ux_sources: [], actio_assignee: null, replay: null },
};

function launcher(canLaunch = true) {
  const writePrompt = vi.fn(async () => "prompt.md");
  return { writePrompt, launcher: new SessionGen5ImplementLauncher({ writePrompt, canLaunch: () => canLaunch }) };
}

describe("SessionGen5ImplementLauncher (CC-GEN5-DRIVE-09)", () => {
  it("T9a が断る起動は作業ツリーもプロンプトも作らずに断る (組織モード・一覧に無い名乗り)", async () => {
    for (const personalProduct of [null, "not-a-personal-product"]) {
      const t = launcher();
      const result = await t.launcher.launch(PROJECT, { branch: "gen5/implement-x", prompt: "p", personalProduct });
      expect(result).toMatchObject({ ok: false, kind: "refused", reason: expect.stringContaining(PERSONAL_CONTRACT_REFUSED) });
      expect(t.writePrompt).not.toHaveBeenCalled();
    }
  });

  it("本体 checkout が無ければ不正、 費用の停止中は起こせない (再試行)", async () => {
    // 一覧にある名乗りで T9a を通した後の分岐だけを見る。
    const request = { branch: "gen5/implement-x", prompt: "p", personalProduct: "gen5-implement" };
    expect(await launcher().launcher.launch({ ...PROJECT, repoPath: null }, request)).toMatchObject({ ok: false, kind: "invalid" });
    const stopped = launcher(false);
    expect(await stopped.launcher.launch(PROJECT, request)).toMatchObject({ ok: false, kind: "unavailable" });
    expect(stopped.writePrompt).not.toHaveBeenCalled();
  });
});
