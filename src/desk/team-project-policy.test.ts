import { describe, expect, it } from "vitest";
import { resolveTeamDeskProject } from "./team-project-policy.js";

const projects = [
  { code: "Cc", repoOrigin: "https://github.com/LUDIARS/Concordia.git", repoPath: "/work/Concordia" },
  { code: "Li", repoOrigin: "https://github.com/LUDIARS/Lictor", repoPath: "/work/Lictor" },
  { code: "Local", repoOrigin: null, repoPath: "/work/Local" },
];

describe("team AI request project ownership", () => {
  it("matches equivalent registered GitHub origins", () => {
    expect(resolveTeamDeskProject(["ssh://git@github.com/ludiars/concordia.git"], projects)).toBe(projects[0]);
  });

  it("rejects unknown, foreign host, or ambiguous bindings", () => {
    expect(resolveTeamDeskProject(["https://example.com/LUDIARS/Concordia"], projects)).toBeNull();
    expect(resolveTeamDeskProject(["LUDIARS/Unknown"], projects)).toBeNull();
    expect(resolveTeamDeskProject(["LUDIARS/Concordia", "LUDIARS/Lictor"], projects)).toBeNull();
  });
});
