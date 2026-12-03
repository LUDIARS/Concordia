type Lock = { packages: Record<string, unknown> };

export function applyViteLockPatch(
  before: Lock,
  release: { name: string; version: string; dist: { tarball: string; integrity: string } },
): Lock | null;
