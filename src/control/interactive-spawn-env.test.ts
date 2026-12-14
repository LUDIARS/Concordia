import { describe, expect, it } from "vitest";
import { interactiveSpawnEnvironment } from "./interactive-spawn-env.js";

describe("interactiveSpawnEnvironment", () => {
  it("keeps Codex interactive when passing an initial prompt file", () => {
    expect(interactiveSpawnEnvironment("codex", "prompts/initial.md")).toEqual({
      CONCORDIA_DELEGATION_PROMPT_FILE: "prompts/initial.md",
      LICTOR_CODEX_TRANSPORT: "legacy",
    });
  });

  it("passes the initial prompt file without overriding Claude transport", () => {
    // claude には同じファイルを起動引数でも渡す (spec/feature/launch-brief-delivery.md §1)。
    expect(interactiveSpawnEnvironment("claude", "prompts/initial.md")).toEqual({
      CONCORDIA_DELEGATION_PROMPT_FILE: "prompts/initial.md",
      LICTOR_INITIAL_PROMPT_FILE: "prompts/initial.md",
    });
    expect(interactiveSpawnEnvironment("claude", "prompts/initial.md", { launchArgument: false })).toEqual({
      CONCORDIA_DELEGATION_PROMPT_FILE: "prompts/initial.md",
    });
  });

  it("omits the prompt variable when there is no initial prompt file", () => {
    expect(interactiveSpawnEnvironment("codex", null)).toEqual({ LICTOR_CODEX_TRANSPORT: "legacy" });
    expect(interactiveSpawnEnvironment("claude", null)).toEqual({});
  });
});
