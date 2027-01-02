import { readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";

/**
 * service-link 登録マニフェストの形の検査。登録そのもの (実配備) は行わない。
 * @implements spec/feature/service-chain.md
 */
describe("service-link registration manifest", () => {
  const manifest = JSON.parse(readFileSync("spec/feature/service-link-registration.json", "utf8")) as {
    self: string;
    peers: Array<{ service: string; flag: string; receiver: string; scopes_for_concordia: string[] }>;
    delegation_callers: { scopes_for_caller: string[] };
    registration_steps: string[];
  };

  it("covers every peer Concordia can call, with its flag and receiver state", () => {
    expect(manifest.self).toBe("concordia");
    expect(manifest.peers.map((p) => p.service)).toEqual(["excubitor", "revisor", "actio", "memoria"]);
    for (const peer of manifest.peers) {
      expect(peer.flag).toMatch(/^CONCORDIA_SERVICE_LINK(_[A-Z]+)?$/);
      expect(peer.receiver.length).toBeGreaterThan(0);
      for (const scope of peer.scopes_for_concordia) expect(scope).toMatch(/^[a-z-]+:[a-z]+$/);
    }
  });

  it("keeps Actio marked unmerged so its flag is not enabled early", () => {
    const actio = manifest.peers.find((p) => p.service === "actio")!;
    expect(actio.receiver).toContain("未マージ");
    expect(actio.scopes_for_concordia).toContain("actio-task:read");
  });

  it("contains no secret material and lists the operator steps", () => {
    const raw = readFileSync("spec/feature/service-link-registration.json", "utf8");
    expect(raw).not.toMatch(/PRIVATE KEY|client_secret|password/i);
    expect(manifest.delegation_callers.scopes_for_caller).toEqual(["delegation:write", "delegation:read"]);
    expect(manifest.registration_steps.join("\n")).toContain("list-service-links");
  });
});
