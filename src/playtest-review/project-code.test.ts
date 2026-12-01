import { describe, expect, it } from "vitest";
import { resolvePlaytestProjectCode } from "./project-code.js";

const registered = [
  { code: "GAME", project: "GAME" },
  { code: "Mn", project: "Manus" },
  { code: "MN", project: "BetaGame" },
  { code: "Bg", project: "Board" },
];

describe("resolvePlaytestProjectCode", () => {
  it("keeps a code that is registered exactly", () => {
    expect(resolvePlaytestProjectCode("GAME", registered)).toBe("GAME");
    expect(resolvePlaytestProjectCode("Mn", registered)).toBe("Mn");
  });

  it("maps a game id to the one registration whose code differs only by case", () => {
    expect(resolvePlaytestProjectCode("game", registered)).toBe("GAME");
  });

  it("maps a game id to the registration whose project name matches ignoring case", () => {
    expect(resolvePlaytestProjectCode("board", registered)).toBe("Bg");
  });

  it("leaves the game id alone when the case-folded match is ambiguous", () => {
    expect(resolvePlaytestProjectCode("mn", registered)).toBe("mn");
  });

  it("leaves an unknown game id alone", () => {
    expect(resolvePlaytestProjectCode("other", registered)).toBe("other");
    expect(resolvePlaytestProjectCode("game", [])).toBe("game");
  });
});
