// Install only in the owner's interactive Claude Code profile. No network or credential reads.
import { mkdir, open, readFile, rename, rm, stat } from "node:fs/promises";
import { dirname, isAbsolute } from "node:path";
import { randomUUID } from "node:crypto";

const path = process.argv[2];
let tmp;
function windowOf(raw, now) {
  const pct = raw?.used_percentage;
  const reset = raw?.resets_at;
  if (typeof pct !== "number" || !Number.isFinite(pct) || pct < 0 || pct > 100 ||
      !Number.isSafeInteger(reset) || reset <= now) return null;
  return { usedPct: pct, resetAt: reset };
}
try {
  if (!path || !isAbsolute(path)) throw new Error("absolute path required");
  const chunks = [];
  let bytes = 0;
  for await (const chunk of process.stdin) {
    bytes += chunk.length;
    if (bytes > 1024 * 1024) throw new Error("statusLine input too large");
    chunks.push(chunk);
  }
  const data = JSON.parse(Buffer.concat(chunks).toString("utf8"));
  const now = Math.floor(Date.now() / 1000);
  const fiveHour = windowOf(data?.rate_limits?.five_hour, now);
  const sevenDay = windowOf(data?.rate_limits?.seven_day, now);
  const parts = [];
  if (fiveHour) parts.push("5h " + fiveHour.usedPct + "%");
  if (sevenDay) parts.push("7d " + sevenDay.usedPct + "%");
  process.stdout.write(parts.join(" | "));
  // No values before first response, on API-key accounts, or after windows expire.
  if (fiveHour || sevenDay) {
    await mkdir(dirname(path), { recursive: true, mode: 0o700 });
    const dir = await stat(dirname(path));
    if (process.platform !== "win32" && ((dir.mode & 0o077) !== 0 || dir.uid !== process.getuid())) {
      throw new Error("private owner directory required");
    }
    let previous = null;
    try { previous = JSON.parse(await readFile(path, "utf8")); } catch { /* no snapshot */ }
    // statusLine can redraw without a new provider observation. Do not extend freshness on repeats.
    if (previous?.version !== 1 || JSON.stringify(previous.fiveHour) !== JSON.stringify(fiveHour) ||
        JSON.stringify(previous.sevenDay) !== JSON.stringify(sevenDay)) {
      const payload = { version: 1, receivedAtSec: now, fiveHour, sevenDay };
      tmp = path + "." + randomUUID() + ".tmp";
      const fd = await open(tmp, "wx", 0o600);
      try { await fd.writeFile(JSON.stringify(payload)); } finally { await fd.close(); }
      await rename(tmp, path);
      tmp = undefined;
    }
  }
} catch {
  // Never print the stdin payload, tokens, paths, or exception details.
  process.stderr.write("owner Claude statusLine snapshot unavailable\n");
} finally {
  if (tmp) await rm(tmp, { force: true }).catch(() => {});
}
