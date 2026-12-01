import { describe, expect, it } from "vitest";
import { extractPowerShellCommand } from "./command-extraction.js";

describe("extracting the command from a message (CC-PSRUN-02)", () => {
  it.each([
    ["これを実行して\n```powershell\nGet-Date\nGet-Location\n```\nお願いします", "Get-Date\nGet-Location"],
    ["```ps1\nGet-Date\n```", "Get-Date"],
    ["```\nGet-Date\n```", "Get-Date"],
    ["```Get-Date```", "Get-Date"],
    ["```json\n{}\n```\n```powershell\nGet-Date\n```", "Get-Date"],
  ])("takes %j", (message, command) => {
    expect(extractPowerShellCommand(message)).toEqual({ ok: true, command });
  });

  it.each([
    ["", "本文がありません"],
    ["Get-Date", "コードブロックが無い"],
    ["`Get-Date`", "コードブロックが無い"],
    ["``Get-Date``", "コードブロックが無い"],
    ["ありがとう。\nGet-Date を試しました。", "コードブロックが無い"],
    ["```powershell\nGet-Date", "閉じていない"],
    ["```powershell\nA\n```\n```powershell\nB\n```", "複数"],
    ["```bash\nrm -rf x\n```", "以外の言語"],
    ["```text\nGet-Date\n```", "以外の言語"],
    ["```powershell\n   \n```", "空"],
  ])("refuses %j", (message, reason) => {
    const result = extractPowerShellCommand(message);
    expect(result.ok).toBe(false);
    if (!result.ok) expect(result.reason).toContain(reason);
  });
});
