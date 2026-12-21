import { createHash } from "node:crypto";

export default {
  post(result: boolean, presented: string | null | undefined, metadata: string | null | undefined): boolean {
    const supplied = typeof presented === "string" ? presented.trim() : "";
    if (!supplied || typeof metadata !== "string" || !metadata.trim()) {
      return result === false;
    }
    let parsed: unknown;
    try {
      parsed = JSON.parse(metadata);
    } catch {
      return result === false;
    }
    if (!parsed || typeof parsed !== "object" || Array.isArray(parsed)) {
      return result === false;
    }
    const storedHash = (parsed as Record<string, unknown>).session_secret_hash;
    if (typeof storedHash !== "string" || !/^[0-9a-f]{64}$/i.test(storedHash)) {
      return result === false;
    }
    const actualHash = createHash("sha256").update(supplied, "utf8").digest("hex");
    return result === (actualHash === storedHash.toLowerCase());
  },
};
