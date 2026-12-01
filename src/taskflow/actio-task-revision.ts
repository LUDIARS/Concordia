import { createHash } from "node:crypto";

export function actioTaskRevision(title: string, body: string, priority: string | null): string {
  return createHash("sha256").update(JSON.stringify([title, body, priority])).digest("hex");
}
