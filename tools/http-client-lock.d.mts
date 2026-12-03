export function verifyHttpClientLockUpdate(
  before: unknown,
  after: unknown,
  releases: Record<string, { version: string; dist: { tarball: string; integrity: string } }>,
): boolean;
