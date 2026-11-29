import { describe, expect, it } from "vitest";
import { BUILD_PLATFORMS, planBuildPlatforms } from "./build-platform-policy.js";

describe("planBuildPlatforms", () => {
  it("lists the three platform locations", () => {
    expect(BUILD_PLATFORMS).toEqual({
      windows: { os: "windows", location: "hq" },
      macos: { os: "macos", location: "gromac" },
      linux: { os: "linux", location: "codex-cloud" },
    });
  });

  it.each(["LUDIARS/Other", "Other/Concordia"])("keeps Windows only for %s", repository => {
    expect(planBuildPlatforms(repository, ["macos", "linux"])).toEqual({
      local: BUILD_PLATFORMS.windows,
      remote: [],
    });
  });

  it.each(["LUDIARS/Revisor", "LUDIARS/Excubitor", "ludiars/concordia"])(
    "adds only explicitly required remote platforms for %s", repository => {
      expect(planBuildPlatforms(repository, []).remote).toEqual([]);
      expect(planBuildPlatforms(repository, ["windows"]).remote).toEqual([]);
      expect(planBuildPlatforms(repository, ["linux"]).remote).toEqual([
        { repository, platform: BUILD_PLATFORMS.linux },
      ]);
      expect(planBuildPlatforms(repository, ["linux", "macos", "macos", "windows"])).toEqual({
        local: BUILD_PLATFORMS.windows,
        remote: [
          { repository, platform: BUILD_PLATFORMS.macos },
          { repository, platform: BUILD_PLATFORMS.linux },
        ],
      });
    },
  );
});
